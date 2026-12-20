/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lx_sys.c
 *	The calls of a Linux process about itself: its end, its numbers,
 *	its memory, the clocks, random bytes and the machine (design 5.10).
 *
 *	The memory a Linux program maps is the process's reservations
 *	(umem.c, include/ts/umem.h): a writable mapping is made of pages
 *	when they are first touched, as on Linux; one asked writable and
 *	executable at once is written and run by turns, so that no page is
 *	both (W^X). The heap of brk is not given: a C library then takes its
 *	memory with mmap.
 */

#include "lx/lx.h"
#include "obj/obj.h"
#include <ts/proc.h>
#include <ts/psx.h>
#include <ts/umem.h>
#include <ts/time.h>
#include <ts/svc.h>
#include <ts/so.h>
#include <tm/tmonitor.h>

/* ---------------------------------------------------------------- the end and the numbers */

EXPORT BINT lx_exit_group( UD code, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();

	if ( lp != NULL && lp->vtsk != 0 ) {
		knl_lx_vexit(lp, (INT)( code & 0xFF ));	/* a vfork child: its own number ends (no return) */
	}
	ts_ext_prc((INT)( code & 0xFF ));	/* no return */
	return 0;
}

/* A vfork child's own number, not its parent's process's it runs in */
EXPORT BINT lx_getpid( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();

	return ( lp != NULL ) ? lp->pid : ts_get_pid();
}

EXPORT BINT lx_getppid( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();
	ID	pp;

	if ( lp != NULL && lp->vparent != NULL ) {
		return lp->vparent->pid;
	}
	pp = ts_get_ppid();

	return ( pp > 0 ) ? pp : 0;
}

/*
 * The numbers of the user and groups the process acts for: those of its
 * credentials (the object layer's), made by knl_fs_uid_of as stat makes
 * the owner and group of a file, so that a file the process made shows
 * the number getuid answers. Only the system (no credentials of a user)
 * is 0. The real, effective and saved numbers are one: TessronOS has no
 * setuid, a process changes its user only by logging in.
 */
EXPORT UINT knl_lx_uid( ID pid )
{
	return knl_fs_uid_of(&knl_ob_crd_of(pid)->user);
}

EXPORT UINT knl_lx_gid( ID pid )
{
	CONST T_OBCRD	*c = knl_ob_crd_of(pid);

	return ( c->ngrp > 0 ) ? knl_fs_uid_of(&c->grp[0]) : 0;
}

EXPORT BINT lx_getuid( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )	{ return (BINT)knl_lx_uid(ts_get_pid()); }
EXPORT BINT lx_getgid( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )	{ return (BINT)knl_lx_gid(ts_get_pid()); }

/* getresuid and getresgid: the three numbers, all the same */
LOCAL BINT res_out( UINT id, UD ur, UD ue, UD us )
{
	UW	v = (UW)id;

	if ( !knl_lx_cpout(ur, &v, sizeof(v)) || !knl_lx_cpout(ue, &v, sizeof(v))
	  || !knl_lx_cpout(us, &v, sizeof(v)) ) return -LX_EFAULT;
	return 0;
}

EXPORT BINT lx_getresuid( UD ur, UD ue, UD us, UD a3, UD a4, UD a5 )
{
	return res_out(knl_lx_uid(ts_get_pid()), ur, ue, us);
}

EXPORT BINT lx_getresgid( UD ur, UD ue, UD us, UD a3, UD a4, UD a5 )
{
	return res_out(knl_lx_gid(ts_get_pid()), ur, ue, us);
}

/* struct utsname: six fields of 65 bytes */
#define UTS_LEN		65

EXPORT BINT lx_uname( UD ubuf, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	char	u[UTS_LEN * 6];

	knl_memset(u, 0, sizeof(u));
	knl_strcpy(&u[UTS_LEN * 0], LX_UTS_SYSNAME);
	if ( so_gethostname(&u[UTS_LEN * 1], UTS_LEN - 1) < 0 || u[UTS_LEN * 1] == '\0' ) {
		knl_strcpy(&u[UTS_LEN * 1], "tessronos");	/* the network settings name none */
	}
	knl_strcpy(&u[UTS_LEN * 2], LX_UTS_RELEASE);
	knl_strcpy(&u[UTS_LEN * 3], LX_UTS_VERSION);
	knl_strcpy(&u[UTS_LEN * 4], knl_lx_platform);
	knl_strcpy(&u[UTS_LEN * 5], "(none)");
	return knl_lx_cpout(ubuf, u, sizeof(u)) ? 0 : -LX_EFAULT;
}

IMPORT UD   knl_pf_free_count( INT zone );		/* sysman/pfalloc.c */
IMPORT UD   knl_pf_total_count( INT zone );
IMPORT void knl_obprc_load( UD la[3], INT *p_nprc );	/* obj/obprc.c */

/*
 * sysinfo: the time since the start, the load averages and the number of
 * processes as /proc/loadavg gives them, and the memory as /proc/meminfo
 * does (the page frames of all zones), in bytes (mem_unit 1). There is no
 * swap, and no memory is set aside as shared or as buffers.
 */
#define SI_LOAD_SHIFT	16
#define LA_SHIFT	11

EXPORT BINT lx_sysinfo( UD ubuf, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	UD	s[14];			/* struct sysinfo: 112 bytes on 64 bit machines */
	UD	ns = 0, la[3];
	INT	nprc = 0, i;

	knl_memset(s, 0, sizeof(s));
	(void)ts_get_mono(&ns);
	knl_obprc_load(la, &nprc);
	s[0] = ns / 1000000000ULL;		/* uptime */
	for ( i = 0; i < 3; i++ ) {
		s[1 + i] = la[i] << ( SI_LOAD_SHIFT - LA_SHIFT );	/* loads */
	}
	s[4] = knl_pf_total_count(-1) * PAGE_SIZE;	/* totalram */
	s[5] = knl_pf_free_count(-1) * PAGE_SIZE;	/* freeram */
	s[10] = ( nprc > 0xFFFF ) ? 0xFFFF : (UD)nprc;	/* procs: the 16 bits at 80, of a little-endian machine */
	s[13] = 1;				/* mem_unit: the 32 bits at 104 */
	return knl_lx_cpout(ubuf, s, sizeof(s)) ? 0 : -LX_EFAULT;
}

/*
 * getrusage: the time the process's tasks have run (knl_prc_info, all
 * of it counted as the user's: the kernel does not keep the two apart),
 * the most memory mapped as the largest resident set, and the faults
 * the kernel put right (knl_prc_faults) as the minor ones. RUSAGE_THREAD
 * is answered as RUSAGE_SELF; RUSAGE_CHILDREN is all 0, as the times of
 * the children waited for are not kept.
 */
#define LRUSAGE_SELF		0
#define LRUSAGE_CHILDREN	( (UD)-1 )
#define LRUSAGE_THREAD		1

IMPORT ER knl_prc_faults( ID pid, UD out[3] );		/* proc.c */

EXPORT BINT lx_getrusage( UD who, UD uru, UD a2, UD a3, UD a4, UD a5 )
{
	D	ru[18];			/* struct rusage: two timevals and 14 longs, 144 bytes */
	T_PRCINFO pi;
	UD	fl[3];

	if ( who != LRUSAGE_SELF && who != LRUSAGE_CHILDREN && who != LRUSAGE_THREAD ) {
		return -LX_EINVAL;
	}
	knl_memset(ru, 0, sizeof(ru));
	if ( who != LRUSAGE_CHILDREN && knl_prc_info(ts_get_pid(), &pi) >= E_OK ) {
		ru[0] = (D)( pi.cpu_ms / 1000 );		/* ru_utime */
		ru[1] = (D)( ( pi.cpu_ms % 1000 ) * 1000 );
		ru[4] = (D)( pi.memsz >> 10 );			/* ru_maxrss, KB */
		if ( knl_prc_faults(ts_get_pid(), fl) >= E_OK ) {
			ru[8] = (D)( fl[0] + fl[1] + fl[2] );	/* ru_minflt */
		}
	}
	return knl_lx_cpout(uru, ru, sizeof(ru)) ? 0 : -LX_EFAULT;
}

/* times: as getrusage, in clock ticks (AT_CLKTCK, 100 a second); answers the ticks since the start */
EXPORT BINT lx_times( UD utms, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	D	t[4];			/* struct tms: utime stime cutime cstime */
	T_PRCINFO pi;
	UD	ns = 0;

	knl_memset(t, 0, sizeof(t));
	if ( knl_prc_info(ts_get_pid(), &pi) >= E_OK ) t[0] = (D)( pi.cpu_ms / 10 );
	if ( utms != 0 && !knl_lx_cpout(utms, t, sizeof(t)) ) return -LX_EFAULT;
	(void)ts_get_mono(&ns);
	return (BINT)( ns / 10000000ULL );
}

/*
 * getgroups: every group of the credentials, the first (getgid) too, as
 * Linux's login puts the primary group among the supplementary ones; the
 * system has none
 */
EXPORT BINT lx_getgroups( UD n, UD ulist, UD a2, UD a3, UD a4, UD a5 )
{
	CONST T_OBCRD	*c = knl_ob_crd_of(ts_get_pid());
	INT		k = ( c->ngrp > 0 ) ? c->ngrp : 0, i;
	UW		v;

	if ( (INT)n < 0 ) return -LX_EINVAL;
	if ( k > CNF_OB_MAX_GROUPS ) k = CNF_OB_MAX_GROUPS;
	if ( n == 0 ) return k;
	if ( (INT)n < k ) return -LX_EINVAL;
	for ( i = 0; i < k; i++ ) {
		v = (UW)knl_fs_uid_of(&c->grp[i]);
		if ( !knl_lx_cpout(ulist + (UD)i * sizeof(v), &v, sizeof(v)) ) return -LX_EFAULT;
	}
	return k;
}

/* ---------------------------------------------------------------- memory */

#define LPROT_READ	0x1
#define LPROT_WRITE	0x2
#define LPROT_EXEC	0x4

#define LMAP_SHARED	0x01
#define LMAP_PRIVATE	0x02
#define LMAP_FIXED	0x10
#define LMAP_ANONYMOUS	0x20
#define LMAP_FIXED_NOREPLACE 0x100000

#define LMADV_DONTNEED	4
#define LMADV_FREE	8

LOCAL UINT ts_prot( UD prot )
{
	if ( ( prot & LPROT_EXEC ) != 0 ) {
		return ( ( prot & LPROT_WRITE ) != 0 ) ? TS_MEM_JIT : TS_MEM_EXEC;
	}
	if ( ( prot & LPROT_WRITE ) != 0 ) return TS_MEM_RW;
	if ( ( prot & LPROT_READ ) != 0 ) return TS_MEM_READ;
	return TS_MEM_NONE;
}

EXPORT BINT lx_brk( UD addr, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	LXPRC	*lp = knl_lx_me();

	return ( lp != NULL ) ? (BINT)lp->brk_cur : 0;
}

EXPORT BINT lx_mmap( UD addr, UD len, UD prot, UD flags, UD fd, UD off )
{
	void	*va;
	ER	er;
	UD	want;
	BOOL	file, shared;
	BINT	r;

	if ( len == 0 || ( addr & ( PAGE_SIZE - 1 ) ) != 0 || ( off & ( PAGE_SIZE - 1 ) ) != 0 ) {
		return -LX_EINVAL;
	}
	if ( ( flags & ( LMAP_SHARED | LMAP_PRIVATE ) ) == 0 ) {
		return -LX_EINVAL;
	}
	if ( ( flags & ( LMAP_FIXED | LMAP_FIXED_NOREPLACE ) ) != 0 && addr < LX_MIN_VA ) {
		return -LX_EPERM;	/* below mmap_min_addr, as Linux refuses it */
	}
	file = (BOOL)( ( flags & LMAP_ANONYMOUS ) == 0 );
	shared = (BOOL)( ( flags & LMAP_SHARED ) != 0 && ( flags & ( LMAP_FIXED | LMAP_FIXED_NOREPLACE ) ) == 0
			 && ( prot & LPROT_EXEC ) == 0 && ( prot & ( LPROT_READ | LPROT_WRITE ) ) != 0 );
	if ( file ) {
		/*
		 * MAP_SHARED is a segment of the shared window (lx_shm.c), which
		 * is where the window has room: one at a fixed address is a copy
		 * of the file's bytes, as a private mapping is, and may not be
		 * written, which would have to reach the file
		 */
		if ( ( flags & LMAP_SHARED ) != 0 && !shared && ( prot & LPROT_WRITE ) != 0 ) {
			return -LX_ENODEV;
		}
		if ( !knl_lx_fd_ok(fd) ) {
			return -LX_EBADF;
		}
	}
	want = len;
	len = ( len + PAGE_SIZE - 1 ) & ~(UD)( PAGE_SIZE - 1 );
	if ( shared ) {
		/* the same pages for every process that maps them, and the file's (design 5.10.17) */
		return knl_lx_shm_mmap(fd, len, prot, off, !file);
	}
	if ( ( flags & LMAP_FIXED ) != 0 ) {
		(void)ts_unm_mem((void *)(UBINT)addr, (SZ)len);
	}
	va = (void *)(UBINT)addr;
	er = ts_map_mem(&va, (SZ)len, 0, file ? TS_MEM_RW : ts_prot(prot));
	if ( er < E_OK ) {
		return -LX_ENOMEM;
	}
	if ( ( flags & ( LMAP_FIXED | LMAP_FIXED_NOREPLACE ) ) != 0 && (UD)(UBINT)va != addr ) {
		(void)ts_unm_mem(va, (SZ)len);
		return ( flags & LMAP_FIXED ) ? -LX_ENOMEM : -LX_EEXIST;
	}
	if ( file ) {
		/* the bytes read in, past the end of the file left 0, then the protection asked for */
		r = knl_lx_file_fill(fd, (UD)(UBINT)va, want, off);
		if ( r >= 0 ) {
			LXPRC	*lp = knl_lx_me();

			if ( lp != NULL ) {
				__atomic_add_fetch(&lp->st_mapn, 1, __ATOMIC_RELAXED);
				__atomic_add_fetch(&lp->st_mapb, want, __ATOMIC_RELAXED);
			}
		}
		if ( r >= 0 && ts_prot(prot) != TS_MEM_RW ) {
			r = ( ts_ctl_mem(va, (SZ)len, ts_prot(prot)) < E_OK ) ? -LX_ENOMEM : 0;
		}
		if ( r < 0 ) {
			(void)ts_unm_mem(va, (SZ)len);
			return r;
		}
	}
	return (BINT)(UBINT)va;
}

EXPORT BINT lx_munmap( UD addr, UD len, UD a2, UD a3, UD a4, UD a5 )
{
	if ( ( addr & ( PAGE_SIZE - 1 ) ) != 0 || len == 0 ) {
		return -LX_EINVAL;
	}
	len = ( len + PAGE_SIZE - 1 ) & ~(UD)( PAGE_SIZE - 1 );
	if ( knl_lx_shm_munmap(addr, len) ) {
		return 0;			/* a MAP_SHARED segment: written back, and let go of (lx_shm.c) */
	}
	(void)ts_unm_mem((void *)(UBINT)addr, (SZ)len);	/* nothing mapped there is no error on Linux */
	return 0;
}

EXPORT BINT lx_mprotect( UD addr, UD len, UD prot, UD a3, UD a4, UD a5 )
{
	ER	er;

	if ( ( addr & ( PAGE_SIZE - 1 ) ) != 0 ) {
		return -LX_EINVAL;
	}
	if ( len == 0 ) {
		return 0;
	}
	len = ( len + PAGE_SIZE - 1 ) & ~(UD)( PAGE_SIZE - 1 );
	if ( addr < TS_MEM_BASE || addr >= TS_MEM_END ) {
		/* the program's image: kept as the loader mapped it (design 5.10.4) */
		return ( ( prot & LPROT_EXEC ) != 0 && ( prot & LPROT_WRITE ) != 0 ) ? -LX_EACCES : 0;
	}
	er = ts_ctl_mem((void *)(UBINT)addr, (SZ)len, ts_prot(prot));
	return ( er < E_OK ) ? -LX_ENOMEM : 0;
}

EXPORT BINT lx_madvise( UD addr, UD len, UD advice, UD a3, UD a4, UD a5 )
{
	if ( ( addr & ( PAGE_SIZE - 1 ) ) != 0 ) {
		return -LX_EINVAL;
	}
	/*
	 * An advice Linux does not know is EINVAL, as Linux answers it
	 * (Bun asks with 0xffffffff to see that it is told so): NORMAL to
	 * DONTNEED (0-4), FREE, REMOVE, DONTFORK, DOFORK (8-11), HUGEPAGE
	 * to COLLAPSE (14-25). MERGEABLE and UNMERGEABLE (12, 13) are
	 * EINVAL as on a Linux without KSM.
	 */
	if ( !( advice <= 4 || ( advice >= 8 && advice <= 11 ) || ( advice >= 14 && advice <= 25 ) ) ) {
		return -LX_EINVAL;
	}
	if ( ( advice == LMADV_DONTNEED || advice == LMADV_FREE ) && len > 0 ) {
		len = ( len + PAGE_SIZE - 1 ) & ~(UD)( PAGE_SIZE - 1 );
		(void)ts_ctl_mem((void *)(UBINT)addr, (SZ)len, TS_MEM_DISCARD);
	}
	return 0;			/* the others are hints */
}

#define LMREMAP_MAYMOVE		1
#define LMREMAP_FIXED		2
#define LMREMAP_DONTUNMAP	4
#define MREMAP_PIECE		( 64 * 1024 )

/* len bytes of the process's from src to dst, through the kernel in pieces */
LOCAL BINT mem_move( UD dst, UD src, UD len )
{
	UB	*b = (UB *)Kmalloc(MREMAP_PIECE);
	UD	done, n;

	if ( b == NULL ) return -LX_ENOMEM;
	for ( done = 0; done < len; done += n ) {
		n = ( len - done > MREMAP_PIECE ) ? MREMAP_PIECE : len - done;
		if ( !knl_lx_cpin(b, src + done, (SZ)n) || !knl_lx_cpout(dst + done, b, (SZ)n) ) {
			Kfree(b);
			return -LX_EFAULT;
		}
	}
	Kfree(b);
	return 0;
}

IMPORT ER	knl_prc_mem_prot( void *adr, SZ size, UINT *p_prot );		/* proc.c */
IMPORT BOOL	knl_lx_img_prot( LXPRC *lp, UBINT va, UD len, UINT *p_prot );	/* lx_load.c */

/*
 * What the stretch [old, old + size) allows (TS_MEM_*), which the pages
 * mremap puts in its place keep, as Linux's moved mapping keeps its
 * protection: of the reservations, all of it alike (else EFAULT, as a
 * stretch over two mappings is on Linux); of the image, as its segment
 * was loaded; the rest the process has (its stack) is read and write.
 */
LOCAL BINT old_prot( UD old, UD size, UINT *p_prot )
{
	if ( old >= TS_MEM_BASE && old < TS_MEM_END ) {
		return ( knl_prc_mem_prot((void *)(UBINT)old, (SZ)size, p_prot) >= E_OK ) ? 0 : -LX_EFAULT;
	}
	if ( !knl_lx_uok(old, (SZ)size, FALSE) ) return -LX_EFAULT;
	if ( !knl_lx_img_prot(knl_lx_me(), (UBINT)old, size, p_prot) ) *p_prot = TS_MEM_RW;
	return 0;
}

/*
 * mremap: smaller in place (the end let go), larger in place when the
 * addresses after it are free, else, with MREMAP_MAYMOVE, a new stretch
 * the contents are copied to, the old one let go (kept with
 * MREMAP_DONTUNMAP); MREMAP_FIXED puts it at new_addr. A stretch not
 * wholly the process's is EFAULT; one that cannot grow in place and may
 * not move ENOMEM, which musl's pthread_getattr_np counts on to find the
 * main thread's stack. The new pages allow what the old ones did (Bun
 * moves the code of its image so, and runs it there); a stretch written
 * and run by turns is made writable while it is copied, as the kernel
 * reads none of its pages that is executable.
 */
EXPORT BINT lx_mremap( UD old, UD old_size, UD new_size, UD flags, UD new_addr, UD a5 )
{
	void	*va;
	UD	keep;
	UINT	prot;
	BINT	r;

	if ( ( old & ( PAGE_SIZE - 1 ) ) != 0 || ( flags & ~(UD)7 ) != 0 ) return -LX_EINVAL;
	if ( ( flags & ( LMREMAP_FIXED | LMREMAP_DONTUNMAP ) ) != 0 && ( flags & LMREMAP_MAYMOVE ) == 0 ) {
		return -LX_EINVAL;
	}
	old_size = ( old_size + PAGE_SIZE - 1 ) & ~(UD)( PAGE_SIZE - 1 );
	new_size = ( new_size + PAGE_SIZE - 1 ) & ~(UD)( PAGE_SIZE - 1 );
	if ( old_size == 0 || new_size == 0 ) return -LX_EINVAL;
	if ( old >= SHM_WINDOW_BASE && old < SHM_WINDOW_END ) {
		/* a MAP_SHARED segment keeps to its pages while it is mapped (lx_shm.c) */
		return ( new_size <= old_size && ( flags & ( LMREMAP_FIXED | LMREMAP_DONTUNMAP ) ) == 0 ) ? (BINT)old : -LX_ENOMEM;
	}
	if ( ( flags & LMREMAP_FIXED ) != 0 && ( new_addr & ( PAGE_SIZE - 1 ) ) != 0 ) return -LX_EINVAL;
	if ( ( flags & LMREMAP_FIXED ) != 0 && new_addr < LX_MIN_VA ) return -LX_EPERM;	/* below mmap_min_addr */
	r = old_prot(old, old_size, &prot);
	if ( r < 0 ) return r;

	if ( ( flags & ( LMREMAP_FIXED | LMREMAP_DONTUNMAP ) ) == 0 ) {
		if ( new_size <= old_size ) {
			if ( new_size < old_size ) {
				(void)ts_unm_mem((void *)(UBINT)( old + new_size ), (SZ)( old_size - new_size ));
			}
			return (BINT)old;
		}
		/* larger in place: only where the stretch after it is free */
		if ( old >= TS_MEM_BASE && old + new_size <= TS_MEM_END
		  && !knl_lx_uok(old + old_size, PAGE_SIZE, FALSE) ) {
			va = (void *)(UBINT)( old + old_size );
			if ( ts_map_mem(&va, (SZ)( new_size - old_size ), 0, prot) >= E_OK ) {
				if ( (UD)(UBINT)va == old + old_size ) return (BINT)old;
				(void)ts_unm_mem(va, (SZ)( new_size - old_size ));
			}
		}
		if ( ( flags & LMREMAP_MAYMOVE ) == 0 ) return -LX_ENOMEM;
	}

	/* moved */
	va = NULL;
	if ( ( flags & LMREMAP_FIXED ) != 0 ) {
		if ( new_addr < old + old_size && old < new_addr + new_size ) return -LX_EINVAL;
		(void)ts_unm_mem((void *)(UBINT)new_addr, (SZ)new_size);
		va = (void *)(UBINT)new_addr;
	}
	if ( ts_map_mem(&va, (SZ)new_size, 0, ( prot == TS_MEM_NONE ) ? TS_MEM_NONE : TS_MEM_RW) < E_OK ) {
		return -LX_ENOMEM;
	}
	if ( ( flags & LMREMAP_FIXED ) != 0 && (UD)(UBINT)va != new_addr ) {
		(void)ts_unm_mem(va, (SZ)new_size);
		return -LX_ENOMEM;
	}
	r = 0;
	if ( prot != TS_MEM_NONE ) {
		/* a stretch with no access holds nothing (TS_MEM_NONE): there is nothing to copy */
		if ( prot == TS_MEM_JIT ) (void)ts_ctl_mem((void *)(UBINT)old, (SZ)old_size, TS_MEM_RW);
		keep = ( new_size < old_size ) ? new_size : old_size;
		r = mem_move((UD)(UBINT)va, old, keep);
		if ( r == 0 && prot != TS_MEM_RW && ts_ctl_mem(va, (SZ)new_size, prot) < E_OK ) r = -LX_ENOMEM;
		if ( prot == TS_MEM_JIT && ( r < 0 || ( flags & LMREMAP_DONTUNMAP ) != 0 ) ) {
			(void)ts_ctl_mem((void *)(UBINT)old, (SZ)old_size, TS_MEM_JIT);
		}
	}
	if ( r < 0 ) {
		(void)ts_unm_mem(va, (SZ)new_size);
		return r;
	}
	if ( ( flags & LMREMAP_DONTUNMAP ) == 0 ) {
		(void)ts_unm_mem((void *)(UBINT)old, (SZ)old_size);
	} else {
		/*
		 * As Linux: the old stretch stays, empty (TS_MEM_DISCARD). The
		 * image is not of the reservations and stays as it is: the
		 * pages of a segment not written hold what the file has, as
		 * those of a file's private mapping read it again on Linux.
		 */
		(void)ts_ctl_mem((void *)(UBINT)old, (SZ)old_size, TS_MEM_DISCARD);
	}
	return (BINT)(UBINT)va;
}

/* ---------------------------------------------------------------- clocks */

#define LCLOCK_REALTIME		0
#define LCLOCK_MONOTONIC	1
#define LCLOCK_PROCESS_CPUTIME	2
#define LCLOCK_THREAD_CPUTIME	3
#define LCLOCK_MONOTONIC_RAW	4
#define LCLOCK_REALTIME_COARSE	5
#define LCLOCK_MONOTONIC_COARSE	6
#define LCLOCK_BOOTTIME		7
#define LCLOCK_REALTIME_ALARM	8
#define LCLOCK_BOOTTIME_ALARM	9

/* The time of a clock in ns, or -errno */
LOCAL BINT clock_ns( UD clk, D *p_ns )
{
	UD	now = 0;
	D	real = 0;

	switch ( clk ) {
	  case LCLOCK_REALTIME:
	  case LCLOCK_REALTIME_COARSE:
	  case LCLOCK_REALTIME_ALARM:
		/* the clock the times of files are taken from, so that none is ahead of it */
		(void)ts_get_real(&real);
		*p_ns = real + (D)LX_TS_EPOCH * 1000000000LL;
		return 0;
	  case LCLOCK_MONOTONIC:
	  case LCLOCK_MONOTONIC_RAW:
	  case LCLOCK_MONOTONIC_COARSE:
	  case LCLOCK_BOOTTIME:
	  case LCLOCK_BOOTTIME_ALARM:
	  case LCLOCK_PROCESS_CPUTIME:
	  case LCLOCK_THREAD_CPUTIME:
		(void)ts_get_mono(&now);
		*p_ns = (D)now;
		return 0;
	  default:
		return -LX_EINVAL;
	}
}

EXPORT BINT knl_lx_clock_ns( UD clk, D *p_ns )
{
	return clock_ns(clk, p_ns);
}

EXPORT BINT lx_clock_gettime( UD clk, UD uts, UD a2, UD a3, UD a4, UD a5 )
{
	D	ns, ts[2];
	BINT	r = clock_ns(clk, &ns);

	if ( r < 0 ) return r;
	ts[0] = ns / 1000000000LL;
	ts[1] = ns % 1000000000LL;
	return knl_lx_cpout(uts, ts, sizeof(ts)) ? 0 : -LX_EFAULT;
}

EXPORT BINT lx_clock_getres( UD clk, UD uts, UD a2, UD a3, UD a4, UD a5 )
{
	D	ns, ts[2] = { 0, 1 };
	BINT	r = clock_ns(clk, &ns);

	if ( r < 0 ) return r;
	if ( uts == 0 ) return 0;
	return knl_lx_cpout(uts, ts, sizeof(ts)) ? 0 : -LX_EFAULT;
}

EXPORT BINT lx_gettimeofday( UD utv, UD utz, UD a2, UD a3, UD a4, UD a5 )
{
	D	ns, tv[2];

	(void)clock_ns(LCLOCK_REALTIME, &ns);
	tv[0] = ns / 1000000000LL;
	tv[1] = ( ns % 1000000000LL ) / 1000;
	if ( utv != 0 && !knl_lx_cpout(utv, tv, sizeof(tv)) ) return -LX_EFAULT;
	if ( utz != 0 ) {
		W	tz[2] = { 0, 0 };

		if ( !knl_lx_cpout(utz, tz, sizeof(tz)) ) return -LX_EFAULT;
	}
	return 0;
}

/*
 * A sleep of ns, cut short with EINTR by a signal to be handed over or
 * the end of the process (design 5.10.7); *p_left what was left
 */
LOCAL BINT sleep_ns( D ns, D *p_left )
{
	UD	end = 0, now = 0, left;
	LXTHR	*t = knl_lx_thr_me();

	(void)ts_get_mono(&end);
	end += (UD)ns;
	*p_left = 0;
	for ( ;; ) {
		(void)ts_get_mono(&now);
		if ( now >= end ) return 0;
		left = end - now;
		if ( knl_psx_intr() ) {
			*p_left = (D)left;
			return -LX_EINTR;
		}
		if ( t != NULL ) {
			(void)knl_lx_nap(t, (TMO_U)( left / 1000ULL + 1 ));	/* a signal for this thread wakes it */
		} else if ( left >= 2000000ULL ) {
			(void)knl_psx_sig_wait((TMO)( ( left > 100000000ULL ? 100000000ULL : left ) / 1000000ULL ));
		} else {
			(void)tk_dly_tsk_u((RELTIM_U)( left / 1000ULL + 1 ));
		}
	}
}

/* What was left of a sleep into a struct timespec */
LOCAL void rem_out( UD urem, D left )
{
	D	ts[2];

	if ( urem == 0 ) return;
	ts[0] = left / 1000000000LL;
	ts[1] = left % 1000000000LL;
	(void)knl_lx_cpout(urem, ts, sizeof(ts));
}

LOCAL BINT ts_in( UD uts, D *p_ns )
{
	D	ts[2];

	if ( !knl_lx_cpin(ts, uts, sizeof(ts)) ) return -LX_EFAULT;
	if ( ts[0] < 0 || ts[1] < 0 || ts[1] >= 1000000000LL ) return -LX_EINVAL;
	*p_ns = ts[0] * 1000000000LL + ts[1];
	return 0;
}

EXPORT BINT lx_nanosleep( UD ureq, UD urem, UD a2, UD a3, UD a4, UD a5 )
{
	D	ns, left;
	BINT	r = ts_in(ureq, &ns);

	if ( r < 0 ) return r;
	r = sleep_ns(ns, &left);
	if ( r == -LX_EINTR ) rem_out(urem, left);
	return r;
}

#define TIMER_ABSTIME	1

EXPORT BINT lx_clock_nanosleep( UD clk, UD flags, UD ureq, UD urem, UD a4, UD a5 )
{
	D	ns, now;
	BINT	r = ts_in(ureq, &ns);

	if ( r < 0 ) return r;
	if ( ( flags & TIMER_ABSTIME ) != 0 ) {
		r = clock_ns(clk, &now);
		if ( r < 0 ) return r;
		ns = ( ns > now ) ? ns - now : 0;
	} else if ( clock_ns(clk, &now) < 0 ) {
		return -LX_EINVAL;
	}
	r = sleep_ns(ns, &now);
	if ( r == -LX_EINTR && ( flags & TIMER_ABSTIME ) == 0 ) rem_out(urem, now);
	return ( r < 0 ) ? -r : 0;		/* clock_nanosleep answers the error itself */
}

/* ---------------------------------------------------------------- the rest */

#define GRND_MAX	( 32 * 1024 * 1024 )

EXPORT BINT lx_getrandom( UD ubuf, UD len, UD flags, UD a3, UD a4, UD a5 )
{
	UB	b[256];
	UD	done = 0, n;

	if ( len > GRND_MAX ) len = GRND_MAX;
	if ( !knl_lx_uok(ubuf, (SZ)len, TRUE) ) return -LX_EFAULT;
	while ( done < len ) {
		n = ( len - done > sizeof(b) ) ? sizeof(b) : len - done;
		(void)ts_get_random(b, (SZ)n);
		if ( !knl_lx_cpout(ubuf + done, b, (SZ)n) ) return -LX_EFAULT;
		done += n;
	}
	return (BINT)done;
}

EXPORT BINT lx_sched_yield( UD a0, UD a1, UD a2, UD a3, UD a4, UD a5 )
{
	(void)tk_rot_rdq(TPRI_RUN);
	return 0;
}

#define RLIMIT_STACK	3
#define RLIMIT_NOFILE	7
#define RLIM_INFINITY	(~(UD)0)

LOCAL void rlim_of( UD res, UD r[2] )
{
	switch ( res ) {
	  case RLIMIT_STACK:	r[0] = 8ULL << 20; r[1] = RLIM_INFINITY; break;
	  case RLIMIT_NOFILE:	r[0] = LX_FD_MAX; r[1] = LX_FD_MAX; break;
	  default:		r[0] = RLIM_INFINITY; r[1] = RLIM_INFINITY; break;
	}
}

EXPORT BINT lx_prlimit64( UD pid, UD res, UD unew, UD uold, UD a4, UD a5 )
{
	UD	r[2];

	if ( pid != 0 && (ID)pid != ts_get_pid() ) return -LX_EPERM;
	if ( res >= 16 ) return -LX_EINVAL;
	rlim_of(res, r);
	if ( uold != 0 && !knl_lx_cpout(uold, r, sizeof(r)) ) return -LX_EFAULT;
	return 0;			/* a new limit is taken and not kept (design 5.10.8) */
}

EXPORT BINT lx_getrlimit( UD res, UD uold, UD a2, UD a3, UD a4, UD a5 )
{
	return lx_prlimit64(0, res, 0, uold, 0, 0);
}

EXPORT BINT lx_sched_getaffinity( UD pid, UD len, UD umask, UD a3, UD a4, UD a5 )
{
	UB	m[128];
	UINT	n = (UINT)knl_num_prc, i;

	if ( len < 8 || ( len & 7 ) != 0 ) return -LX_EINVAL;
	if ( len > sizeof(m) ) len = sizeof(m);
	knl_memset(m, 0, sizeof(m));
	for ( i = 0; i < n && i < len * 8; i++ ) m[i / 8] |= (UB)( 1U << ( i % 8 ) );
	return knl_lx_cpout(umask, m, (SZ)len) ? (BINT)len : -LX_EFAULT;
}

/* ---------------------------------------------------------------- nice (design 5.10.15) */

#define LPRIO_PROCESS	0
#define LPRIO_PGRP	1
#define LPRIO_USER	2

IMPORT ER  knl_prc_nice( ID pid, INT *p_nice, PRI *p_base );	/* proc.c */
IMPORT ER  knl_prc_set_nice( ID pid, INT nice );

/* Whether the caller acts as an administrator (design 8.7), the system's processes too */
LOCAL BOOL me_admin( void )
{
	return knl_ob_is_admin(knl_ob_crd_of(ts_get_pid()));
}

/* Whether process pid is one of the set which and who name */
LOCAL BOOL prio_of_set( ID pid, UD which, UD who )
{
	T_PRCINFO	pi;

	switch ( which ) {
	case LPRIO_PROCESS:
		return (BOOL)( pid == (ID)who );
	case LPRIO_PGRP:
		return (BOOL)( knl_prc_info(pid, &pi) >= E_OK && !pi.done && pi.pgid == (ID)who );
	case LPRIO_USER:
		return (BOOL)( knl_prc_info(pid, &pi) >= E_OK && !pi.done && knl_lx_uid(pid) == (UINT)who );
	default:
		return FALSE;
	}
}

/* who 0 as the caller: itself, its group, its user */
LOCAL UD prio_who( UD which, UD who )
{
	T_PRCINFO	pi;
	ID		me = ts_get_pid();

	if ( (UW)who != 0 ) return (UW)who;
	switch ( which ) {
	case LPRIO_PROCESS:	return (UD)me;
	case LPRIO_PGRP:	return ( knl_prc_info(me, &pi) >= E_OK ) ? (UD)pi.pgid : (UD)me;
	default:		return (UD)knl_lx_uid(me);
	}
}

/*
 * The processes of a set that the caller sees (knl_obprc_sees: another
 * user's process is not there for one who is not an administrator, as
 * in /proc): how many put into *p_pids (Kmalloc'd, NULL for none)
 */
LOCAL INT prio_set( UD which, UD who, ID **p_pids )
{
	ID	*all;
	INT	n, i, k = 0;

	*p_pids = NULL;
	if ( which == LPRIO_PROCESS ) {
		if ( !knl_obprc_sees((ID)who) ) return 0;
		all = (ID *)Kmalloc(sizeof(ID));
		if ( all == NULL ) return 0;
		all[0] = (ID)who;
		*p_pids = all;
		return 1;
	}
	n = knl_prc_list_all(&all);
	for ( i = 0; i < n && all != NULL; i++ ) {
		if ( prio_of_set(all[i], which, who) && knl_obprc_sees(all[i]) ) all[k++] = all[i];
	}
	if ( k == 0 && all != NULL ) {
		Kfree(all);
		all = NULL;
	}
	*p_pids = all;
	return k;
}

/*
 * getpriority: the least nice value of the set, as 20 - nice (1..40),
 * the kernel's answer that the C library turns back; ESRCH for none
 */
EXPORT BINT lx_getpriority( UD which, UD who, UD a2, UD a3, UD a4, UD a5 )
{
	ID	*pids;
	INT	n, i, nice, best = 20;
	BOOL	any = FALSE;

	if ( which > LPRIO_USER ) return -LX_EINVAL;
	n = prio_set(which, prio_who(which, who), &pids);
	for ( i = 0; i < n; i++ ) {
		if ( knl_prc_nice(pids[i], &nice, NULL) < E_OK ) continue;
		if ( !any || nice < best ) best = nice;
		any = TRUE;
	}
	if ( pids != NULL ) Kfree(pids);
	return any ? (BINT)( 20 - best ) : -LX_ESRCH;
}

/*
 * setpriority: each process of the set given the nice value, as on
 * Linux: another user's process only by an administrator (EPERM), and
 * a value lower than the process has (more of the processors) only by
 * an administrator (EACCES), as CAP_SYS_NICE is asked for on Linux.
 * The value is taken into -20..19. ESRCH for no process.
 */
EXPORT BINT lx_setpriority( UD which, UD who, UD prio, UD a3, UD a4, UD a5 )
{
	CONST T_OBCRD	*me = knl_ob_crd_of(ts_get_pid());
	ID		*pids;
	INT		n, i, nice = (INT)prio, cur;
	BOOL		adm = me_admin(), any = FALSE;
	BINT		r = 0;

	if ( which > LPRIO_USER ) return -LX_EINVAL;
	if ( nice < -20 ) nice = -20;
	if ( nice > 19 ) nice = 19;
	n = prio_set(which, prio_who(which, who), &pids);
	for ( i = 0; i < n; i++ ) {
		if ( knl_prc_nice(pids[i], &cur, NULL) < E_OK ) continue;
		any = TRUE;
		if ( !adm && ts_uuid_cmp(&knl_ob_crd_of(pids[i])->user, &me->user) != 0 ) {
			r = -LX_EPERM;
		} else if ( !adm && nice < cur ) {
			r = -LX_EACCES;
		} else if ( knl_prc_set_nice(pids[i], nice) < E_OK && r == 0 ) {
			r = -LX_ESRCH;
		}
	}
	if ( pids != NULL ) Kfree(pids);
	return any ? r : -LX_ESRCH;
}

/* ---------------------------------------------------------------- the kernel's log (dmesg) */

/*
 * syslog (klogctl): what went to the console, kept by the console
 * (lib/libtm), read and cleared as Linux's ring of the kernel's
 * messages is. As Linux with dmesg_restrict 1, every action is the
 * administrators' (and the system's); anyone else is told EPERM.
 * Clearing moves where READ_ALL starts from, not what the console keeps
 * for its other readers. READ takes what has come since the last READ,
 * waiting for something when there is nothing yet.
 */
#define SYSLOG_CLOSE		0
#define SYSLOG_OPEN		1
#define SYSLOG_READ		2
#define SYSLOG_READ_ALL		3
#define SYSLOG_READ_CLEAR	4
#define SYSLOG_CLEAR		5
#define SYSLOG_CONSOLE_OFF	6
#define SYSLOG_CONSOLE_ON	7
#define SYSLOG_CONSOLE_LEVEL	8
#define SYSLOG_SIZE_UNREAD	9
#define SYSLOG_SIZE_BUFFER	10
#define KLOG_WAIT_MS		100

IMPORT UD  tm_log_at( void );			/* lib/libtm/libtm.c */
IMPORT INT tm_log_size( void );

LOCAL UD	klog_clear = 0;		/* where READ_ALL starts: bytes ever written when it was cleared */
LOCAL UD	klog_rd = 0;		/* where READ goes on from */

/* From *p_pos on, at most len bytes into the process's ubuf: how many, or -EFAULT / -ENOMEM */
LOCAL BINT klog_copy( UD *p_pos, UD ubuf, INT len )
{
	UB	*b;
	INT	n;
	BINT	r;

	if ( len <= 0 ) return 0;
	b = (UB *)Kmalloc((SZ)len);
	if ( b == NULL ) return -LX_ENOMEM;
	n = tm_log_read_tag(p_pos, b, len, TM_LOG_ALL);
	r = ( n > 0 && !knl_lx_cpout(ubuf, b, (SZ)n) ) ? -LX_EFAULT : (BINT)n;
	Kfree(b);
	return r;
}

EXPORT BINT lx_syslog( UD type, UD ubuf, UD ulen, UD a3, UD a4, UD a5 )
{
	INT	len = (INT)ulen, size = tm_log_size();
	UD	end, pos;
	BINT	r;

	if ( !me_admin() ) return -LX_EPERM;
	switch ( type ) {
	case SYSLOG_CLOSE:
	case SYSLOG_OPEN:
	case SYSLOG_CONSOLE_OFF:
	case SYSLOG_CONSOLE_ON:
		return 0;
	case SYSLOG_CONSOLE_LEVEL:
		return ( len >= 1 && len <= 8 ) ? 0 : -LX_EINVAL;
	case SYSLOG_SIZE_BUFFER:
		return size;
	case SYSLOG_SIZE_UNREAD:
		end = tm_log_at();
		if ( end - klog_rd > (UD)size ) return size;
		return (BINT)( end - klog_rd );
	case SYSLOG_CLEAR:
		klog_clear = tm_log_at();
		return 0;
	case SYSLOG_READ:
		if ( ubuf == 0 || len < 0 ) return -LX_EINVAL;
		if ( len == 0 ) return 0;
		if ( len > size ) len = size;
		for ( ;; ) {
			pos = __atomic_load_n(&klog_rd, __ATOMIC_RELAXED);
			if ( tm_log_at() > pos ) {
				r = klog_copy(&pos, ubuf, len);
				if ( r != 0 ) {
					__atomic_store_n(&klog_rd, pos, __ATOMIC_RELAXED);
					return r;
				}
			}
			if ( knl_psx_intr() ) return -LX_EINTR;
			(void)tk_dly_tsk(KLOG_WAIT_MS);
		}
	case SYSLOG_READ_ALL:
	case SYSLOG_READ_CLEAR:
		if ( ubuf == 0 || len < 0 ) return -LX_EINVAL;
		if ( len > size ) len = size;
		end = tm_log_at();
		pos = ( end > (UD)len ) ? end - (UD)len : 0;		/* the newest len bytes */
		if ( pos < klog_clear ) pos = klog_clear;
		r = klog_copy(&pos, ubuf, len);
		if ( r >= 0 && type == SYSLOG_READ_CLEAR ) klog_clear = end;
		return r;
	default:
		return -LX_EINVAL;
	}
}

