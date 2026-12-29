/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	klstat.h
 *	What the kernel's lock costs, place by place (design 8.6.2,
 *	include/ts/klstat.h): the table and its calls, taken in by smp.c of
 *	the processor core with CNF_KLOCK_STAT, next to the taking and the
 *	letting go of the lock that fill it. smp.c has kl_now() before it.
 *
 *	Kept under the lock itself, so nothing here needs to be atomic.
 */

#ifndef _KLSTAT_
#define _KLSTAT_

#include <ts/klstat.h>
#include <ts/time.h>

#define KL_SITES	96

LOCAL T_KLSITE	kl_site[KL_SITES];
LOCAL T_KLSITE	kl_all;
LOCAL T_KLSITE	kl_rest;		/* places that found the table full */
LOCAL INT	kl_nsite = 0;
LOCAL T_KLSITE	*kl_held;		/* where the lock was taken from now */
LOCAL UD	kl_since;		/* and when */

/* The bins' upper edges in ticks, worked out once (knl_cntfrq is known by the first holding) */
LOCAL UD	kl_edge[KL_HIST_N - 1];

LOCAL INT kl_bin( UD ticks )
{
	INT	k;

	if ( kl_edge[0] == 0 ) {
		for ( k = 0; k < KL_HIST_N - 1; k++ ) {
			kl_edge[k] = (UD)knl_cntfrq * ( (UD)1 << k ) / 1000000U;
			if ( kl_edge[k] == 0 ) kl_edge[k] = 1;
		}
	}
	for ( k = 0; k < KL_HIST_N - 1 && ticks >= kl_edge[k]; k++ ) ;
	return k;
}

LOCAL void kl_note_hold( T_KLSITE *s, UD held )
{
	INT	b = kl_bin(held);

	if ( held > s->hold_max ) s->hold_max = held;
	if ( held > kl_all.hold_max ) kl_all.hold_max = held;
	s->hold_hist[b]++;
	kl_all.hold_hist[b]++;
}

LOCAL T_KLSITE *kl_site_of( UBINT pc )
{
	INT	i;

	for ( i = 0; i < kl_nsite; i++ ) {
		if ( kl_site[i].pc == pc ) return &kl_site[i];
	}
	if ( kl_nsite == KL_SITES ) {
		return &kl_rest;
	}
	kl_site[kl_nsite].pc = pc;
	return &kl_site[kl_nsite++];
}

EXPORT void knl_klock_stat_clear( void )
{
	UINT	s = knl_lock_kernel();

	knl_memset(kl_site, 0, sizeof(kl_site));
	knl_memset(&kl_all, 0, sizeof(kl_all));
	knl_memset(&kl_rest, 0, sizeof(kl_rest));
	kl_nsite = 0;
	kl_held = &kl_rest;			/* this taking is not counted */
	knl_unlock_kernel(s);
}

EXPORT INT knl_klock_stat( T_KLSITE *all, T_KLSITE *sites, INT n )
{
	UINT	s = knl_lock_kernel();
	INT	i, k, got, used[KL_SITES];

	if ( all != NULL ) *all = kl_all;
	got = kl_nsite;
	for ( i = 0; i < kl_nsite; i++ ) used[i] = 0;
	for ( k = 0; sites != NULL && k < n && k < kl_nsite; k++ ) {
		INT	best = -1;

		for ( i = 0; i < kl_nsite; i++ ) {
			if ( !used[i] && ( best < 0 || kl_site[i].wait + kl_site[i].hold
						       > kl_site[best].wait + kl_site[best].hold ) ) {
				best = i;
			}
		}
		used[best] = 1;
		sites[k] = kl_site[best];
	}
	knl_unlock_kernel(s);
	return got;
}

#endif /* _KLSTAT_ */
