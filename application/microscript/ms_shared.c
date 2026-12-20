/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ms_shared.c
 *	Micro Script: what the scripts of one session share
 *
 *	$GV[0]..$GV[49] and the global names of getgnm/setgnm/delgnm live
 *	in a memory object of the session the process belongs to (design
 *	8.7.8), found by the relationship SYSROLE_MS_SHARED. The kernel
 *	makes it with the session, its owner's alone, and throws it away at
 *	the logout, so the scripts of one person share it and another
 *	person's never see it. A process that cannot have it keeps them to
 *	itself.
 *
 *	Record 0 is MSSHARED below, mapped into each script's process at the
 *	same address: the variables, and the lock the names are taken with.
 *	It is zeros as the kernel makes it; the first script to map it
 *	writes the magic, and the variables are 0 until set.
 *	Record 1 holds the names, however many and however long, one after
 *	another: each a GNMENT, its bytes (no 0 at the end) and as many 0s as
 *	bring the next to a multiple of 4. The record grows as names are
 *	set and is written again without a name deleted, through the
 *	object's calls, so a process mapped before it grew still reads all
 *	of it. The lock holds the number of the process that has it; one
 *	held for longer than GNM_LOCK_MS is taken from it, as its process
 *	may have ended with it held.
 *
 *	A C program may use the same object, the same way.
 */

#include "ms.h"
#include <string.h>
#include <stdlib.h>
#include <ts/sysdef.h>

#define MS_SHARED_MAGIC	0x4D534732U	/* "MSG2" */
#define GNM_REC		1
#define GNM_LOCK_MS	2000

typedef struct {
	UW	magic;
	W	gv[50];
	W	lock;			/* the names: 0 free, else the process that has them */
	W	resv;
} MSSHARED;

typedef struct {
	W	val;
	W	len;			/* bytes of the name that follows */
} GNMENT;

static MSSHARED	*sh;
static MSSHARED	own;			/* when the shared one cannot be had */
static ID	shkey;
static UB	*own_nm;		/* the names, when kept here */
static SZ	own_len, own_cap;

static MSSHARED *shared( void )
{
	T_OBMAP	m;
	TS_UUID	u;
	SZ	asz = 0;
	UW	was = 0;

	if ( sh != NULL ) return sh;
	sh = &own;
	if ( ob_fnd_sys(SYSROLE_MS_SHARED, NULL, &u) < E_OK ) return sh;
	shkey = ob_opn_obj(&u, OB_OP_R | OB_OP_WRITE | OB_OP_RECORD);
	if ( shkey <= 0 ) { shkey = 0; return sh; }
	if ( ob_rea_rec(shkey, GNM_REC, 0, NULL, 0, &asz) >= E_OK ) {
		memset(&m, 0, sizeof(m));
		m.flags = OB_M_WRITE;
		m.size = sizeof(MSSHARED);
		if ( ob_map_rec(shkey, 0, 0, &m) >= E_OK && m.addr != NULL ) {
			MSSHARED	*s = (MSSHARED *)m.addr;

			/* zeros as made: the first to map it marks it laid out so */
			(void)__atomic_compare_exchange_n(&s->magic, &was, MS_SHARED_MAGIC, FALSE,
							  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
			if ( __atomic_load_n(&s->magic, __ATOMIC_ACQUIRE) == MS_SHARED_MAGIC ) {
				sh = s;
				return sh;
			}
			(void)ob_unm_rec(shkey, 0, 0);	/* laid out otherwise: kept here */
		}
	}
	ob_cls_obj(shkey);
	shkey = 0;
	return sh;
}

INT ms_gv_get( INT i )
{
	return ( i >= 0 && i < 50 ) ? shared()->gv[i] : 0;
}

void ms_gv_set( INT i, INT v )
{
	if ( i >= 0 && i < 50 ) shared()->gv[i] = v;
}

/* ---------------------------------------------------------------- the names */

static void gnm_lock( MSSHARED *s )
{
	W	me = (W)ts_get_pid(), was;
	INT	waited = 0;

	if ( s == &own ) return;
	if ( me == 0 ) me = -1;
	for ( ;; ) {
		was = 0;
		if ( __atomic_compare_exchange_n(&s->lock, &was, me, FALSE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) ) return;
		if ( waited >= GNM_LOCK_MS ) {
			/* held this long: its process is taken to have ended holding it */
			if ( __atomic_compare_exchange_n(&s->lock, &was, me, FALSE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) ) return;
			waited = 0;
			continue;
		}
		(void)tk_dly_tsk(1);
		waited++;
	}
}

static void gnm_unlock( MSSHARED *s )
{
	if ( s != &own ) __atomic_store_n(&s->lock, 0, __ATOMIC_RELEASE);
}

static SZ ent_size( W len )
{
	return (SZ)sizeof(GNMENT) + ( ( (SZ)len + 3 ) & ~(SZ)3 );
}

/*
 * The names as they are, whole, into *p_buf (the caller's to free when
 * it is not own_nm); their bytes. -1 when there is no memory.
 */
static SZ gnm_load( MSSHARED *s, UB **p_buf )
{
	SZ	len = 0, asz = 0;
	UB	*b;

	*p_buf = NULL;
	if ( s == &own ) {
		*p_buf = own_nm;
		return own_len;
	}
	if ( ob_rea_rec(shkey, GNM_REC, 0, NULL, 0, &len) < E_OK ) return 0;
	b = (UB *)malloc((size_t)len + 1);
	if ( b == NULL ) return -1;
	if ( len > 0 && ob_rea_rec(shkey, GNM_REC, 0, b, len, &asz) < E_OK ) asz = 0;
	*p_buf = b;
	return asz;
}

static void gnm_unload( UB *b )
{
	if ( b != own_nm ) free(b);
}

/* Where the name is among the names, -1 when it is not there */
static SZ gnm_find( const UB *b, SZ len, const char *name )
{
	SZ	off = 0, n = (SZ)strlen(name);
	GNMENT	e;

	while ( off + (SZ)sizeof(GNMENT) <= len ) {
		memcpy(&e, b + off, sizeof(e));
		if ( e.len < 0 || off + ent_size(e.len) > len ) break;
		if ( (SZ)e.len == n && memcmp(b + off + sizeof(GNMENT), name, (size_t)n) == 0 ) return off;
		off += ent_size(e.len);
	}
	return -1;
}

BOOL ms_gnm_get( const char *name, INT *p_val )
{
	MSSHARED	*s = shared();
	UB		*b;
	SZ		len, off;
	GNMENT		e;
	BOOL		ok = FALSE;

	gnm_lock(s);
	len = gnm_load(s, &b);
	off = ( len > 0 ) ? gnm_find(b, len, name) : -1;
	if ( off >= 0 ) {
		memcpy(&e, b + off, sizeof(e));
		*p_val = e.val;
		ok = TRUE;
	}
	gnm_unload(b);
	gnm_unlock(s);
	return ok;
}

/* A name not there yet put after the others; FALSE when there is no memory */
static BOOL gnm_append( MSSHARED *s, SZ at, const char *name, INT val )
{
	SZ	n = (SZ)strlen(name), esz = ent_size((W)n), asz = 0;
	UB	*e = (UB *)calloc(1, (size_t)esz);
	GNMENT	h;
	BOOL	ok;

	if ( e == NULL ) return FALSE;
	h.val = val;
	h.len = (W)n;
	memcpy(e, &h, sizeof(h));
	memcpy(e + sizeof(h), name, (size_t)n);
	if ( s == &own ) {
		ok = TRUE;
		if ( own_len + esz > own_cap ) {
			SZ	ncap = ( own_cap < 1024 ) ? 1024 : own_cap;
			UB	*nb;

			while ( ncap < own_len + esz ) ncap *= 2;
			nb = (UB *)realloc(own_nm, (size_t)ncap);
			if ( nb == NULL ) ok = FALSE;
			else { own_nm = nb; own_cap = ncap; }
		}
		if ( ok ) {
			memcpy(own_nm + own_len, e, (size_t)esz);
			own_len += esz;
		}
	} else {
		ok = (BOOL)( ob_wri_rec(shkey, GNM_REC, (D)at, e, esz, &asz) >= E_OK );
	}
	free(e);
	return ok;
}

BOOL ms_gnm_set( const char *name, INT val )
{
	MSSHARED	*s = shared();
	UB		*b;
	SZ		len, off, asz = 0;
	BOOL		ok;

	gnm_lock(s);
	len = gnm_load(s, &b);
	if ( len < 0 ) {
		ok = FALSE;
	} else if ( ( off = ( len > 0 ) ? gnm_find(b, len, name) : -1 ) >= 0 ) {
		W	v = val;

		if ( s == &own ) {
			memcpy(own_nm + off, &v, sizeof(v));
			ok = TRUE;
		} else {
			ok = (BOOL)( ob_wri_rec(shkey, GNM_REC, (D)off, &v, sizeof(v), &asz) >= E_OK );
		}
	} else {
		ok = gnm_append(s, len, name, val);
	}
	gnm_unload(b);
	gnm_unlock(s);
	return ok;
}

BOOL ms_gnm_del( const char *name )
{
	MSSHARED	*s = shared();
	UB		*b;
	SZ		len, off, esz, asz = 0;
	GNMENT		e;
	BOOL		ok = FALSE;

	gnm_lock(s);
	len = gnm_load(s, &b);
	off = ( len > 0 ) ? gnm_find(b, len, name) : -1;
	if ( off >= 0 ) {
		/* the names after it moved up over it, and the names written again that much shorter */
		memcpy(&e, b + off, sizeof(e));
		esz = ent_size(e.len);
		memmove(b + off, b + off + esz, (size_t)( len - off - esz ));
		if ( s == &own ) {
			own_len = len - esz;
			ok = TRUE;
		} else {
			ok = (BOOL)( ( len - esz == 0 || ob_wri_rec(shkey, GNM_REC, (D)off, b + off, len - esz - off, &asz) >= E_OK )
				  && ob_trn_rec(shkey, GNM_REC, (UD)( len - esz )) >= E_OK );
		}
	}
	gnm_unload(b);
	gnm_unlock(s);
	return ok;
}

/* Before the process ends: the mapping taken off, the object left for the session's other scripts */
void ms_shared_end( void )
{
	if ( shkey > 0 ) {
		(void)ob_unm_rec(shkey, 0, 0);
		ob_cls_obj(shkey);
		shkey = 0;
	}
	sh = NULL;
	free(own_nm);
	own_nm = NULL;
	own_len = own_cap = 0;
}
