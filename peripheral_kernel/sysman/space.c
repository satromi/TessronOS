/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	space.c
 *	Process spaces (TTBR0), design 6.7.
 *
 *	Three kinds exist:
 *	  - knl_ttbr0_null: an empty L0 table (ASID 0) for kernel tasks, so
 *	    that a stray access below the kernel half faults at once.
 *	  - the system process space (ASID 1): the kernel image's user
 *	    section plus the stacks of the protection level 2 and 3 tasks
 *	    that the kernel itself creates.
 *	  - one space per process (ASID 2 and up), created here and filled
 *	    by the program loader.
 */

#include <sys/machine.h>
#include "kernel.h"
#include "sysdepend/sysdepend.h"
#include "pfalloc.h"
#include "space.h"

/*
 * Taken with interrupts disabled around the ASIDs and the windows handed out: disabling
 * interrupts alone keeps out only this processor.
 */
LOCAL T_SPLOCK	space_lock;

EXPORT UD	knl_ttbr0_null;
EXPORT UD	knl_sysprc_ttbr0;
EXPORT UD	knl_sysprc_l0_pa;

EXPORT T_SPACE	knl_sysprc_space;
EXPORT T_SPACE	*knl_new_task_space = NULL;

/*
 * The page a process's call is given where the kernel met an address
 * of the process that was not there, or not to be written
 * (knl_space_sink). One for every space, and never freed with one.
 */
LOCAL UD	sink_pa = 0;

LOCAL void	stk_forget( UD l0_pa );	/* the places of stacks kept for a space that goes */

IMPORT UBINT	knl_user_start_va;	/* __user_start (VA in the process space) */
IMPORT UBINT	knl_user_text_end_va;
IMPORT UBINT	knl_user_end_va;
IMPORT UBINT	knl_user_lma;		/* physical address of the section in the image */

/*
 * ASID: one per live space, so that switching between processes never
 * has to empty the TLB. 0 and 1 are taken. The processor tells how many
 * bits it has (ID_AA64MMFR0_EL1.ASIDBits): with 16 there are as many
 * ASIDs as there may be processes, with 8 the processes are as many as
 * the ASIDs.
 */
LOCAL UINT	asid_next = ASID_SYSPRC + 1;
LOCAL UINT	asid_top = 255;			/* the highest the processor has */
LOCAL UW	asid_used[(ASID_MAX + 1 + 31) / 32];

LOCAL UD alloc_table( void )
{
	PFRAME	*pf = knl_alloc_pages(0, ZONE_NORMAL, KAF_ZERO);

	if ( pf == NULL ) return 0;
	pf->flags = PF_PTABLE | PF_HEAD;
	return knl_pf_to_pa(pf);
}

LOCAL INT asid_alloc( void )
{
	UINT	imask;
	UINT	a, n;
	INT	got = -1;

	ISpinLock(&space_lock, &imask);
	for ( n = 0, a = asid_next; n <= asid_top; n++, a++ ) {
		if ( a > asid_top ) a = ASID_SYSPRC + 1;
		if ( a % 32 == 0 && asid_used[a / 32] == ~(UW)0 && a + 31 <= asid_top ) {
			a += 31;		/* a whole word taken */
			n += 31;
			continue;
		}
		if ( (asid_used[a / 32] & (1U << (a % 32))) == 0 ) {
			asid_used[a / 32] |= 1U << (a % 32);
			asid_next = a + 1;
			got = (INT)a;
			break;
		}
	}
	ISpinUnlock(&space_lock, &imask);

	return got;
}

LOCAL void asid_free( UINT a )
{
	UINT	imask;

	ISpinLock(&space_lock, &imask);
	asid_used[a / 32] &= ~(1U << (a % 32));
	ISpinUnlock(&space_lock, &imask);
}

EXPORT void knl_space_init( void )
{
	UD	null_pa = alloc_table();
	UD	text_size, data_size;

	knl_sysprc_l0_pa = alloc_table();
	knl_mmu_space_init_root(null_pa);
	knl_mmu_space_init_root(knl_sysprc_l0_pa);
	sink_pa = alloc_table();
	knl_ttbr0_null   = knl_mmu_space_root(null_pa, ASID_NULL);
	knl_sysprc_ttbr0 = knl_mmu_space_root(knl_sysprc_l0_pa, ASID_SYSPRC);

	asid_used[0] = (1U << ASID_NULL) | (1U << ASID_SYSPRC);
	asid_top = knl_mmu_asid_top();

	knl_sysprc_space.l0_pa    = knl_sysprc_l0_pa;
	knl_sysprc_space.ttbr0    = knl_sysprc_ttbr0;
	knl_sysprc_space.asid     = ASID_SYSPRC;
	knl_sysprc_space.stk_next = USER_STACK_TOP;

	/* user section: text pages RO+X (EL0), data pages RW (EL0) */
	text_size = knl_user_text_end_va - knl_user_start_va;
	data_size = knl_user_end_va - knl_user_text_end_va;
	if ( text_size != 0 ) {
		knl_pt_map(knl_sysprc_l0_pa, knl_user_start_va, knl_user_lma, text_size, PTE_PAGE_UTEXT);
	}
	if ( data_size != 0 ) {
		knl_pt_map(knl_sysprc_l0_pa, knl_user_text_end_va, knl_user_lma + text_size, data_size, PTE_PAGE_UDATA);
	}
}

/*
 * A new, empty space
 */
EXPORT ER knl_space_create( T_SPACE *sp )
{
	INT	asid = asid_alloc();

	if ( asid < 0 ) {
		return E_LIMIT;
	}
	sp->l0_pa = alloc_table();
	if ( sp->l0_pa == 0 ) {
		asid_free((UINT)asid);
		return E_NOMEM;
	}
	knl_mmu_space_init_root(sp->l0_pa);
	sp->asid     = (UINT)asid;
	sp->ttbr0    = knl_mmu_space_root(sp->l0_pa, (UINT)asid);
	sp->stk_next = USER_STACK_TOP;

	return E_OK;
}

/*
 * Free every page the space maps and the tables themselves. The caller
 * must be sure that no task of the space runs any more; a processor
 * that has it installed still, idle since, is taken off it first
 * (knl_mmu_space_drop: on x86-64 the kernel's half is reached through
 * the same root). What
 * is mapped in the shared window is not the space's: its tables go,
 * its pages stay with whoever shared them ('keep').
 */
#define SHM_L0_FIRST	( (INT)( SHM_WINDOW_BASE >> 39 ) )
#define SHM_L0_END	( (INT)( SHM_WINDOW_END >> 39 ) )

#ifdef PF_FREE_CHECK
IMPORT void knl_pf_check_owner( UD pa, UBINT va );	/* pfalloc.c: whose a page given up was */
#endif

LOCAL void free_level( UD table_pa, INT level, BOOL keep, UBINT base )
{
	UD	*t = (UD *)PA2VA(table_pa);
	INT	i;

	for ( i = 0; i < ( level == 0 ? PT_USER_ENTRIES : PT_ENTRIES ); i++ ) {
		UD	e = t[i];
		UD	pa;
		BOOL	k = keep || ( level == 0 && i >= SHM_L0_FIRST && i < SHM_L0_END );
		UBINT	va = base | ( (UBINT)i << ( 39 - 9 * level ) );

		if ( (e & PTE_VALID) == 0 ) continue;
		pa = e & PTE_ADDR_MASK;

		/* bits [1:0] are 0b11 for a table at levels 0..2 and for a
		   page at level 3, so the level tells the two apart (on x86-64
		   they are present and writable, which every table entry of a
		   process space is, and a space has no large pages) */
		if ( level < 3 && (e & 3) == 3 ) {
			free_level(pa, level + 1, k, va);
		} else if ( !k && pa != sink_pa && ( e & PTE_SW_SHARED ) == 0 ) {
#ifdef PF_FREE_CHECK
			if ( ( e & PTE_SW_COW ) == 0 ) knl_pf_check_owner(pa, va);
#endif
			knl_upage_put(pa);		/* a mapped page: one shared is its owner's */
		}
		t[i] = 0;
	}
	knl_free_pages(knl_pa_to_pf(table_pa), 0);
}

/*
 * Stretches of the shared window. Each is handed out with a page of
 * nothing after it, so that an overrun faults. One given back
 * (knl_shm_va_free) is kept in a list in address order, joined with
 * its neighbours, and handed out again first fit; one that ends where
 * the untouched part begins (shm_next) goes back into it. Only the
 * caller that has taken the stretch out of every space it was mapped
 * into gives it back, so no space still reaches the pages that were
 * there. A stretch the list has no room for is left unused: the window
 * is 48TB or more, and only stretches that cannot be joined take entries.
 */
#define SHM_FREE_MAX	1024

LOCAL UBINT	shm_next = SHM_WINDOW_BASE;
LOCAL struct {
	UBINT	va;
	UD	len;
}		shm_free[SHM_FREE_MAX];
LOCAL INT	shm_nfree = 0;

EXPORT UBINT knl_shm_va_alloc( UD size )
{
	UINT	imask;
	UBINT	va = 0;
	UD	need;
	INT	i;

	size = ( size + PAGE_SIZE - 1 ) & ~(UD)( PAGE_SIZE - 1 );
	if ( size == 0 ) {
		return 0;
	}
	need = size + PAGE_SIZE;		/* a page apart: an overrun faults */
	ISpinLock(&space_lock, &imask);
	for ( i = 0; i < shm_nfree; i++ ) {
		if ( shm_free[i].len >= need ) {
			va = shm_free[i].va;
			shm_free[i].va += need;
			shm_free[i].len -= need;
			if ( shm_free[i].len == 0 ) {
				for ( ; i + 1 < shm_nfree; i++ ) shm_free[i] = shm_free[i + 1];
				shm_nfree--;
			}
			break;
		}
	}
	if ( va == 0 && shm_next + need <= SHM_WINDOW_END ) {
		va = shm_next;
		shm_next += need;
	}
	ISpinUnlock(&space_lock, &imask);

	return va;
}

EXPORT void knl_shm_va_free( UBINT va, UD size )
{
	UINT	imask;
	UD	len;
	INT	i, k;

	size = ( size + PAGE_SIZE - 1 ) & ~(UD)( PAGE_SIZE - 1 );
	if ( va < SHM_WINDOW_BASE || size == 0 || va + size + PAGE_SIZE > shm_next ) {
		return;
	}
	len = size + PAGE_SIZE;
	ISpinLock(&space_lock, &imask);
	for ( i = 0; i < shm_nfree && shm_free[i].va < va; i++ ) ;
	if ( i > 0 && shm_free[i - 1].va + shm_free[i - 1].len == va ) {
		/* joined to the one before, and to the one after when it now meets it */
		shm_free[i - 1].len += len;
		if ( i < shm_nfree && shm_free[i - 1].va + shm_free[i - 1].len == shm_free[i].va ) {
			shm_free[i - 1].len += shm_free[i].len;
			for ( k = i; k + 1 < shm_nfree; k++ ) shm_free[k] = shm_free[k + 1];
			shm_nfree--;
		}
		i--;
	} else if ( i < shm_nfree && va + len == shm_free[i].va ) {
		shm_free[i].va = va;
		shm_free[i].len += len;
	} else if ( shm_nfree < SHM_FREE_MAX ) {
		for ( k = shm_nfree; k > i; k-- ) shm_free[k] = shm_free[k - 1];
		shm_free[i].va = va;
		shm_free[i].len = len;
		shm_nfree++;
	} else {
		i = -1;				/* no room in the list: left unused */
	}
	if ( i >= 0 && i == shm_nfree - 1 && shm_free[i].va + shm_free[i].len == shm_next ) {
		shm_next = shm_free[i].va;
		shm_nfree--;
	}
	ISpinUnlock(&space_lock, &imask);
}

/* The window's addresses in use and free in the list, for the tests and the log */
EXPORT UD knl_shm_va_used( UD *p_listed )
{
	UINT	imask;
	UD	used, listed = 0;
	INT	i;

	ISpinLock(&space_lock, &imask);
	for ( i = 0; i < shm_nfree; i++ ) listed += shm_free[i].len;
	used = ( shm_next - SHM_WINDOW_BASE ) - listed;
	ISpinUnlock(&space_lock, &imask);
	if ( p_listed != NULL ) *p_listed = listed;
	return used;
}

EXPORT void knl_space_delete( T_SPACE *sp )
{
	if ( sp->l0_pa == 0 ) {
		return;
	}
	stk_forget(sp->l0_pa);
	knl_mmu_space_drop(sp->ttbr0);
	free_level(sp->l0_pa, 0, FALSE, 0);
	knl_tlb_flush_asid(sp->asid);

	asid_free(sp->asid);
	sp->l0_pa = 0;
	sp->ttbr0 = 0;
}

/*
 * The page of nothing put at va in place of what was there, for the
 * kernel to go on with a call that met va not mapped, or not to be
 * written (knl_prc_kfault; called from the exception handler with
 * interrupts disabled). A page of the space's own that it replaces is
 * freed: nothing else maps it, and the process does not run again. A
 * page of the shared window belongs to whoever shared it, and a page of
 * a program image shared by processes (PTE_SW_SHARED) to the image.
 */
EXPORT ER knl_space_sink( T_SPACE *sp, UBINT va )
{
	UD	old;

	if ( sink_pa == 0 || sp->l0_pa == 0 ) {
		return E_NOMEM;
	}
	va &= PAGE_MASK;
	old = knl_pt_entry(sp->l0_pa, va);
	if ( knl_pt_map(sp->l0_pa, va, sink_pa, PAGE_SIZE, PTE_PAGE_UDATA) != E_OK ) {
		return E_NOMEM;
	}
	if ( old != 0 && ( old & PTE_SW_SHARED ) == 0 && ( old & PTE_ADDR_MASK ) != sink_pa
	  && !( va >= SHM_WINDOW_BASE && va < SHM_WINDOW_END ) ) {
		knl_upage_put(old & PTE_ADDR_MASK);
	}
	return E_OK;
}

/*
 * Map zero filled pages into a space (program segments, stacks, heap)
 */
EXPORT ER knl_space_map_zero( T_SPACE *sp, UBINT va, UD size, UD attr )
{
	UD	i, n = (size + PAGE_SIZE - 1) >> PAGE_SHIFT;

	for ( i = 0; i < n; i++ ) {
		PFRAME	*pf = knl_alloc_pages(0, ZONE_NORMAL, KAF_ZERO);

		if ( pf == NULL ) return E_NOMEM;
		if ( knl_pt_map(sp->l0_pa, va + (i << PAGE_SHIFT), knl_pf_to_pa(pf),
				PAGE_SIZE, attr) != E_OK ) {
			knl_free_pages(pf, 0);
			return E_NOMEM;
		}
	}

	return E_OK;
}

/*
 * Kernel view of one page of a space, for filling a segment in.
 *	Returns the linear map address of the page holding 'va'.
 */
EXPORT void *knl_space_page( T_SPACE *sp, UBINT va )
{
	UD	pa = knl_pt_lookup(sp->l0_pa, va & PAGE_MASK);

	if ( pa == ~(UD)0 ) {
		return NULL;
	}
	return (void *)PA2VA(pa + (va & ~PAGE_MASK));
}

/*
 * Change the attributes of a range already mapped (W^X: a segment is
 * written as data and then turned into read only text).
 */
EXPORT ER knl_space_protect( T_SPACE *sp, UBINT va, UD size, UD attr )
{
	UD	i, n = (size + PAGE_SIZE - 1) >> PAGE_SHIFT;

	for ( i = 0; i < n; i++ ) {
		UBINT	p = va + (i << PAGE_SHIFT);
		UD	pa = knl_pt_lookup(sp->l0_pa, p);

		if ( pa == ~(UD)0 ) return E_NOEXS;
		knl_pt_unmap(sp->l0_pa, p, PAGE_SIZE);
		if ( knl_pt_map(sp->l0_pa, p, pa, PAGE_SIZE, attr) != E_OK ) {
			return E_SYS;
		}
	}

	return E_OK;
}

/*
 * The places of user stacks given back, to be handed out again to a
 * stack of the same size in the same space: without them a space that
 * makes and ends tasks would use up its stack area, and the tables for
 * it with it (design 4.6.2). A space's places go with the space. When the
 * list is full a place is not kept, and only that much is lost.
 */
#define STK_FREE_MAX	1024

LOCAL struct {
	UD	l0_pa;			/* the space */
	UBINT	base;
	UD	npages;
}		stk_free[STK_FREE_MAX];
LOCAL INT	stk_nfree = 0;

/* Under space_lock: a place of npages in the space at l0_pa given back before, or 0 */
LOCAL UBINT stk_take( UD l0_pa, UD npages )
{
	INT	i;
	UBINT	base;

	for ( i = stk_nfree - 1; i >= 0; i-- ) {
		if ( stk_free[i].l0_pa == l0_pa && stk_free[i].npages == npages ) {
			base = stk_free[i].base;
			stk_free[i] = stk_free[--stk_nfree];
			return base;
		}
	}
	return 0;
}

LOCAL void stk_keep( UD l0_pa, UBINT base, UD npages )
{
	UINT	imask;

	ISpinLock(&space_lock, &imask);
	if ( stk_nfree < STK_FREE_MAX ) {
		stk_free[stk_nfree].l0_pa = l0_pa;
		stk_free[stk_nfree].base = base;
		stk_free[stk_nfree].npages = npages;
		stk_nfree++;
	}
	ISpinUnlock(&space_lock, &imask);
}

/* The places kept for the space at l0_pa forgotten: the space goes, and its L0 table may be another's next */
LOCAL void stk_forget( UD l0_pa )
{
	UINT	imask;
	INT	i;

	ISpinLock(&space_lock, &imask);
	for ( i = 0; i < stk_nfree; ) {
		if ( stk_free[i].l0_pa == l0_pa ) {
			stk_free[i] = stk_free[--stk_nfree];
		} else {
			i++;
		}
	}
	ISpinUnlock(&space_lock, &imask);
}

/* User stacks kept to be handed out again, in all spaces (the tests) */
EXPORT INT knl_ustack_kept( void )
{
	return stk_nfree;
}

/*
 * User stack in a space: npages plus a guard page below it, at a place
 * given back before when there is one of that size.
 */
EXPORT void *knl_ustack_alloc_sp( T_SPACE *sp, UD npages, void **p_top )
{
	UBINT	top, base, va;
	UINT	imask;
	UD	i;

	(void)knl_pt_reclaim();
	ISpinLock(&space_lock, &imask);
	base = stk_take(sp->l0_pa, npages);
	if ( base != 0 ) {
		top = base + (npages << PAGE_SHIFT);
	} else {
		top = sp->stk_next;
		sp->stk_next -= (npages + 1) << PAGE_SHIFT;
	}
	ISpinUnlock(&space_lock, &imask);
	base = top - (npages << PAGE_SHIFT);

	for ( i = 0, va = base; i < npages; i++, va += PAGE_SIZE ) {
		PFRAME	*pf = knl_alloc_pages(0, ZONE_NORMAL, KAF_ZERO);
		if ( pf == NULL || knl_pt_map(sp->l0_pa, va, knl_pf_to_pa(pf),
					      PAGE_SIZE, PTE_PAGE_UDATA) != E_OK ) {
			if ( pf != NULL ) knl_free_pages(pf, 0);
			knl_ustack_free_sp(sp, (void *)base, i);
			return NULL;
		}
	}
	*p_top = (void *)top;

	return (void *)base;
}

EXPORT void knl_ustack_free_sp( T_SPACE *sp, void *base, UD npages )
{
	knl_ustack_free_l0(sp->l0_pa, base, npages);
}

/*
 * The user stack of a task, taken out of the space whose L0 table is
 * at l0_pa and given back. The page of nothing (knl_space_sink) that
 * may stand in for one of its pages is not the stack's.
 */
EXPORT void knl_ustack_free_l0( UD l0_pa, void *base, UD npages )
{
	UBINT	va = (UBINT)base;
	UD	i;

	for ( i = 0; i < npages; i++, va += PAGE_SIZE ) {
		UD	pa = knl_pt_lookup(l0_pa, va);
		if ( pa != ~(UD)0 ) {
			knl_pt_unmap(l0_pa, va, PAGE_SIZE);
			if ( pa != sink_pa ) {
				knl_upage_put(pa);
			}
		}
	}
	/* the tables left empty go, and the place is handed out again */
	knl_pt_prune(l0_pa, (UBINT)base, npages << PAGE_SHIFT);
	stk_keep(l0_pa, (UBINT)base, npages);
	(void)knl_pt_reclaim();
}

EXPORT void *knl_ustack_alloc( UD npages, void **p_top )
{
	T_SPACE	*sp = ( knl_new_task_space != NULL ) ? knl_new_task_space : &knl_sysprc_space;

	return knl_ustack_alloc_sp(sp, npages, p_top);
}

EXPORT void knl_ustack_free( void *base, UD npages )
{
	knl_ustack_free_sp(&knl_sysprc_space, base, npages);
}

/* ---------------------------------------------------------------- copy on write */

/*
 * A page of a process's space let go by one space that mapped it. A
 * page mapped by more than one space since fork (PTE_SW_COW) counts
 * them in its frame (PFRAME.refcnt, 1 when it is made); the last to let
 * it go frees it.
 */
EXPORT void knl_upage_put( UD pa )
{
	PFRAME	*pf = knl_pa_to_pf(pa);

	if ( pf == NULL ) {
		return;
	}
	if ( __atomic_load_n(&pf->refcnt, __ATOMIC_ACQUIRE) <= 1
	  || __atomic_sub_fetch(&pf->refcnt, 1, __ATOMIC_ACQ_REL) == 0 ) {
		pf->refcnt = 1;
		knl_free_pages(pf, 0);
	}
}

/*
 * fork: every page src maps in the user half mapped into dst, the new
 * space of the child, as Linux and the BSDs do. A page of the process's
 * own is then mapped by both, read-only and marked (PTE_SW_COW, and
 * PTE_SW_COWW when it was writable), one more reference in its frame;
 * the first write to it, in either space, copies it (knl_space_cow).
 * What is not the process's own is mapped as it is: a page of a shared
 * program image (PTE_SW_SHARED) and the page of nothing. The shared
 * window is not copied: what is shared there is mapped by its own calls.
 * Changing an entry of src drops it from every processor's TLB
 * (knl_pt_map). A writable page of the process's own that keep says a
 * call under way is to write is copied for dst at once instead, and
 * stays src's own and writable: the kernel writes it without a fault
 * of its own to copy it. On an error dst holds what was mapped so far,
 * with its references, and is to be deleted.
 */
EXPORT ER knl_space_copy( T_SPACE *dst, T_SPACE *src, BOOL (*keep)( void *ctx, UBINT va ), void *ctx )
{
	UBINT	va;
	UD	e, pa, ne;
	PFRAME	*pf, *npf;
	ER	er;

	dst->stk_next = src->stk_next;
	for ( va = knl_pt_next(src->l0_pa, USER_LOW_VA, USER_STACK_TOP); va < USER_STACK_TOP;
	      va = knl_pt_next(src->l0_pa, va + PAGE_SIZE, USER_STACK_TOP) ) {
		if ( va >= SHM_WINDOW_BASE && va < SHM_WINDOW_END ) {
			va = SHM_WINDOW_END - PAGE_SIZE;
			continue;
		}
		e = knl_pt_entry(src->l0_pa, va);
		if ( e == 0 ) continue;
		pa = e & PTE_ADDR_MASK;
		ne = e & ~PTE_ADDR_MASK;
		if ( ( e & PTE_SW_SHARED ) == 0 && pa != sink_pa ) {
			pf = knl_pa_to_pf(pa);
			if ( pf == NULL ) continue;
			if ( PTE_USER_W(e) && keep != NULL && (*keep)(ctx, va) ) {
				npf = knl_alloc_pages(0, ZONE_NORMAL, 0);
				if ( npf == NULL ) return E_NOMEM;
				knl_memcpy(knl_pf_to_va(npf), PA2VA(pa), PAGE_SIZE);
				er = knl_pt_map(dst->l0_pa, va, knl_pf_to_pa(npf), PAGE_SIZE, ne);
				if ( er < E_OK ) {
					knl_free_pages(npf, 0);
					return er;
				}
				continue;
			}
			if ( PTE_USER_W(e) ) {
				ne = PTE_SET_RO(ne) | PTE_SW_COW | PTE_SW_COWW;
			} else {
				ne |= PTE_SW_COW;
			}
			if ( ne != ( e & ~PTE_ADDR_MASK ) ) {
				er = knl_pt_map(src->l0_pa, va, pa, PAGE_SIZE, ne);
				if ( er < E_OK ) return er;
			}
			__atomic_add_fetch(&pf->refcnt, 1, __ATOMIC_ACQ_REL);
		}
		er = knl_pt_map(dst->l0_pa, va, pa, PAGE_SIZE, ne);
		if ( er < E_OK ) {
			if ( ( e & PTE_SW_SHARED ) == 0 && pa != sink_pa ) knl_upage_put(pa);
			return er;
		}
	}
	return E_OK;
}

/*
 * The page at va of sp made sp's own: a copy when another space still
 * maps it, the page itself when none does any more. Its entry loses the
 * marks, and is writable again when the page was (PTE_SW_COWW). FALSE
 * when the page is not one shared so, or memory runs out. Under the
 * process table's lock, as the other changes of a process's space.
 */
EXPORT BOOL knl_space_cow( T_SPACE *sp, UBINT va )
{
	UD	e, pa, attr;
	PFRAME	*pf, *npf;

	va &= PAGE_MASK;
	e = knl_pt_entry(sp->l0_pa, va);
	if ( e == 0 || ( e & PTE_SW_COW ) == 0 ) {
		return FALSE;
	}
	pa = e & PTE_ADDR_MASK;
	attr = e & ~( PTE_ADDR_MASK | PTE_SW_COW | PTE_SW_COWW );
	if ( ( e & PTE_SW_COWW ) != 0 ) {
		attr = PTE_SET_RW(attr);
	}
	pf = knl_pa_to_pf(pa);
	if ( pf == NULL ) {
		return FALSE;
	}
	if ( __atomic_load_n(&pf->refcnt, __ATOMIC_ACQUIRE) <= 1 ) {
		return ( knl_pt_map(sp->l0_pa, va, pa, PAGE_SIZE, attr) == E_OK );
	}
	npf = knl_alloc_pages(0, ZONE_NORMAL, 0);
	if ( npf == NULL ) {
		return FALSE;
	}
	knl_memcpy(knl_pf_to_va(npf), PA2VA(pa), PAGE_SIZE);
	if ( knl_pt_map(sp->l0_pa, va, knl_pf_to_pa(npf), PAGE_SIZE, attr) != E_OK ) {
		knl_free_pages(npf, 0);
		return FALSE;
	}
	knl_upage_put(pa);
	return TRUE;
}
