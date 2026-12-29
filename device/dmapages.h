/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	dmapages.h
 *	The memory a PCI device reads and writes by itself: its rings, its
 *	descriptors and its buffers
 */

#ifndef __DEVICE_DMAPAGES_H__
#define __DEVICE_DMAPAGES_H__

#include "tkernel/pfalloc.h"

/*
 * 2^order pages of zeros below 4 GB, where every device can address
 * them: where they are, and their physical address in *p_pa. NULL when
 * there is none.
 */
Inline void *knl_dma_pages( UINT order, UD *p_pa )
{
	PFRAME	*pf = knl_alloc_pages(order, ZONE_DMA32, KAF_ZERO | KAF_DMA32);

	if ( pf == NULL ) {
		return NULL;
	}
	*p_pa = knl_pf_to_pa(pf);
	return PA2VA(*p_pa);
}

#endif /* __DEVICE_DMAPAGES_H__ */
