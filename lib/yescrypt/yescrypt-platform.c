/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	yescrypt-platform.c
 *	The memory of yescrypt in the kernel, in place of the hosted one
 *	(mmap or malloc), included by yescrypt-opt.c
 *
 *	A region is pages of the kernel's own taken for one hash
 *	(knl_vmap: each page wherever it lies, at one run of addresses), and
 *	set to 0 before they are given back, so that nothing of a password's
 *	work stays in memory another may be given. The kernel's headers are
 *	not included here: their short type names (B, H, W) are the names of
 *	yescrypt's variables.
 */

#define TS_YESCRYPT_PAGE	4096

extern void *knl_vmap( uint64_t npages, unsigned int flags );
extern void knl_vunmap( void *va, uint64_t npages );

static void *alloc_region(yescrypt_region_t *region, size_t size)
{
	uint64_t npages;
	uint8_t *base = NULL;

	if (size > 0 && size + TS_YESCRYPT_PAGE - 1 > size) {
		npages = (size + TS_YESCRYPT_PAGE - 1) / TS_YESCRYPT_PAGE;
		base = knl_vmap(npages, 0);
	}
	if (base == NULL)
		errno = ENOMEM;
	region->base = base;
	region->aligned = base;		/* pages: aligned far beyond the 64 bytes asked */
	region->base_size = base ? (size + TS_YESCRYPT_PAGE - 1) & ~(size_t)(TS_YESCRYPT_PAGE - 1) : 0;
	region->aligned_size = base ? size : 0;
	return base;
}

static inline void init_region(yescrypt_region_t *region)
{
	region->base = region->aligned = NULL;
	region->base_size = region->aligned_size = 0;
}

static int free_region(yescrypt_region_t *region)
{
	if (region->base) {
		insecure_memzero(region->base, region->base_size);
		knl_vunmap(region->base, region->base_size / TS_YESCRYPT_PAGE);
	}
	init_region(region);
	return 0;
}
