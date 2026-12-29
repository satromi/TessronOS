/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pcie_pc.c
 *	What the PCI Express bus of a PC has of its own (pcie.c has the
 *	rest): the segments behind a host function, whose functions are
 *	numbered and placed here; plain messages, and messages sent again to
 *	another processor; and the lines the ACPI tables name.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/pcie.h>
#include "sysdepend.h"
#include "cpu_msi.h"
#include "sysdepend/cpu/cpu_ext.h"
#include "sysdepend/acpi/acpica/tsacpi_os.h"
#include "../ecam.h"
#include "../pcie_int.h"
#include <ts/dlog.h>

/* ---------------------------------------------------------------- config */

/*
 * A segment of the bus behind a host function, which has its own
 * numbering. The number a function gets here has the segment above the
 * eight bits of its bus, so that everything that takes a bus number goes
 * on working; segment 0 is the machine's own, reached as it always was.
 * The bus number is 16 bits (T_PCIDEV.bus), so there are segments 1 to
 * PCI_SEG_LAST. The table of them doubles when it is full, the one before
 * left in place, so that domain_of reads it without a lock.
 */
#define PCI_SEG_LAST	( 0xffffU >> 8 )
LOCAL T_PCIDOMAIN	**volatile pci_domain = NULL;
LOCAL volatile INT	pci_ndomain = 0;
LOCAL INT		pci_domain_cap = 0;

LOCAL T_PCIDOMAIN *domain_of( UINT bus )
{
	UINT		k = PCI_BUS_SEG(bus);
	INT		n = pci_ndomain;
	T_PCIDOMAIN	**t = pci_domain;

	return ( k >= 1 && k <= (UINT)n && t != NULL ) ? t[k - 1] : NULL;
}

/* Segment 0 is in the flat window the MCFG table names; another is reached through its host */
EXPORT UW knl_pcie_cfg_in( UINT bus, UINT dev, UINT fn, UINT off, INT width )
{
	if ( PCI_BUS_SEG(bus) != 0 ) {
		T_PCIDOMAIN	*g = domain_of(bus);

		return ( g != NULL ) ? g->cfg_rd(g->arg, PCI_BUS_NUM(bus), dev, fn, off, width) : 0xffffffffU;
	}
	return knl_ecam_rd(bus, dev, fn, off, width);
}

EXPORT void knl_pcie_cfg_out( UINT bus, UINT dev, UINT fn, UINT off, UW val, INT width )
{
	if ( PCI_BUS_SEG(bus) != 0 ) {
		T_PCIDOMAIN	*g = domain_of(bus);

		if ( g != NULL ) g->cfg_wr(g->arg, PCI_BUS_NUM(bus), dev, fn, off, val, width);
		return;
	}
	knl_ecam_wr(bus, dev, fn, off, val, width);
}

/* ---------------------------------------------------------------- messages */

/*
 * A function behind a host function has its message taken in by that
 * host: what it is to write and which number comes of it are the host's
 * to say
 */
LOCAL ER msg_for( CONST T_PCIDEV *dev, UINT *p_intno, UD *p_addr, UW *p_data, BOOL *p_routed )
{
	T_PCIDOMAIN	*g = domain_of(dev->bus);

	*p_routed = FALSE;
	if ( g != NULL ) {
		return g->msg(g->arg, dev, p_intno, p_addr, p_data, p_routed);
	}
	return knl_pcie_msg_direct(p_intno, p_addr, p_data);
}

/*
 * Where each message was written, so that it can be written again with
 * another processor's address (SetIntTarget, kernel/tkernel/inttarget.c):
 * an entry of a function's MSI-X table, or its plain MSI capability
 */
#define MSG_NONE	0
#define MSG_MSIX	1
#define MSG_PLAIN	2
#define MSI_CAP_ADDR_LO_W	0x04	/* the plain capability's address, low word */

LOCAL struct {
	UB	kind;
	UB	is64;
	UH	bus;
	UB	dev, fn;
	UH	cap;
	UBINT	entry;			/* MSG_MSIX: the table entry */
} msg_at[N_INTVEC];

LOCAL ER msg_rewrite( UINT intno, UD addr )
{
	UW	ctrl;

	if ( intno >= N_INTVEC ) {
		return E_PAR;
	}
	switch ( msg_at[intno].kind ) {
	case MSG_MSIX: {
		UBINT	t = msg_at[intno].entry;

		ctrl = *(volatile UW *)(t + MSIX_ENT_CTRL);
		*(volatile UW *)(t + MSIX_ENT_CTRL) = ctrl | MSIX_CTRL_MASK;
		DeviceBarrier();
		*(volatile UW *)(t + MSIX_ENT_ADDR_LO) = (UW)addr;
		*(volatile UW *)(t + MSIX_ENT_ADDR_HI) = (UW)( addr >> 32 );
		DeviceBarrier();
		*(volatile UW *)(t + MSIX_ENT_CTRL) = ctrl;
		DeviceBarrier();
		return E_OK;
	}
	case MSG_PLAIN:
		/* the processor is in the low word only: one write, whole */
		ts_pcie_cfg_write(msg_at[intno].bus, msg_at[intno].dev, msg_at[intno].fn,
				  msg_at[intno].cap + MSI_CAP_ADDR_LO_W, (UW)addr, 4);
		return E_OK;
	default:
		return E_OK;		/* not made yet: made with the new address */
	}
}

LOCAL void msg_note( UINT intno, UB kind, CONST T_PCIDEV *dev, UINT cap, UBINT entry )
{
	if ( intno >= N_INTVEC ) {
		return;
	}
	msg_at[intno].bus = dev->bus;
	msg_at[intno].dev = (UB)dev->dev;
	msg_at[intno].fn = (UB)dev->fn;
	msg_at[intno].cap = (UH)cap;
	msg_at[intno].entry = entry;
	msg_at[intno].kind = kind;
	knl_msi_rewrite_hook = msg_rewrite;
}

/* the capability of plain messages (MSI) */
#define MSI_CAP_CTRL		0x02
#define MSI_CAP_ADDR_LO		0x04
#define MSI_CTRL_ENABLE		0x0001
#define MSI_CTRL_MME		0x0070	/* messages enabled: one */
#define MSI_CTRL_64		0x0080
#define MSI_CTRL_PVM		0x0100	/* a mask bit of its own */

/*
 * A function with plain messages (Intel's integrated graphics has no
 * others): one message, its address and data written while the
 * capability is off, and then turned on. Asked for by name, or through
 * ts_pcie_irq_alloc when the function has no MSI-X.
 */
EXPORT ER ts_pcie_msi_plain_alloc( CONST T_PCIDEV *dev, UINT *p_intno )
{
	UW	ctrl, data_off, data;
	UINT	intno, cap;
	UD	addr;
	BOOL	routed;
	ER	er;

	if ( dev == NULL || p_intno == NULL ) {
		return E_PAR;
	}
	if ( knl_pci_msi_range() < E_OK ) {
		return E_NOEXS;
	}
	cap = ts_pcie_cap_find(dev, PCI_CAP_MSI);
	if ( cap == 0 ) {
		return E_NOSPT;
	}
	er = msg_for(dev, &intno, &addr, &data, &routed);
	if ( er < E_OK ) {
		return er;
	}
	ctrl = ts_pcie_cfg_read(dev->bus, dev->dev, dev->fn, cap + MSI_CAP_CTRL, 2);
	ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, cap + MSI_CAP_CTRL,
			  ctrl & ~( MSI_CTRL_ENABLE | MSI_CTRL_MME ), 2);
	ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, cap + MSI_CAP_ADDR_LO, (UW)addr, 4);
	if ( ctrl & MSI_CTRL_64 ) {
		ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, cap + MSI_CAP_ADDR_LO + 4,
				  (UW)( addr >> 32 ), 4);
		data_off = 0x0c;
	} else {
		data_off = 0x08;
	}
	ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, cap + data_off, data, 2);
	if ( ctrl & MSI_CTRL_PVM ) {
		ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, cap + data_off + 4, 0, 4);	/* not masked */
	}
	ctrl = ( ctrl & ~MSI_CTRL_MME ) | MSI_CTRL_ENABLE;
	ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, cap + MSI_CAP_CTRL, ctrl, 2);
	if ( !routed ) msg_note(intno, MSG_PLAIN, dev, cap, 0);

	ctrl = ts_pcie_cfg_read(dev->bus, dev->dev, dev->fn, PCI_COMMAND, 2);
	ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, PCI_COMMAND, ctrl | PCI_CMD_INTX_OFF, 2);
	*p_intno = intno;
	return E_OK;
}

/* A function's MSI-X entry written (knl_pcihost.msg_note) */
LOCAL void msix_note( UINT intno, CONST T_PCIDEV *dev, UINT cap, UBINT entry )
{
	msg_note(intno, MSG_MSIX, dev, cap, entry);
}

/* Entry index of a function's table given a number of its own; the host of a segment takes its messages this way */
EXPORT ER knl_pcie_msix_at( CONST T_PCIDEV *dev, UINT index, UINT *p_intno )
{
	if ( dev == NULL || p_intno == NULL ) {
		return E_PAR;
	}
	return knl_pci_msix_put(dev, index, p_intno, TRUE);
}

/* ---------------------------------------------------------------- segments behind a host function */

#define MB1			U64(0x100000)
#define BR_IO_BASE		0x1c
#define BR_MEM_BASE		0x20
#define BR_PREF_BASE		0x24
#define BR_PREF_BASE_HI		0x28
#define BR_PREF_LIMIT_HI	0x2c
#define BR_IO_BASE_HI		0x30

/* Nothing passes a bridge until its window is set, whatever the firmware left there */
LOCAL void br_close( UINT bus, UINT dev, UINT fn )
{
	ts_pcie_cfg_write(bus, dev, fn, BR_IO_BASE_HI, 0, 4);
	ts_pcie_cfg_write(bus, dev, fn, BR_IO_BASE, 0x00f0, 2);
	ts_pcie_cfg_write(bus, dev, fn, BR_MEM_BASE, 0x0000fff0, 4);
	ts_pcie_cfg_write(bus, dev, fn, BR_PREF_LIMIT_HI, 0, 4);
	ts_pcie_cfg_write(bus, dev, fn, BR_PREF_BASE, 0x0000fff0, 4);
	ts_pcie_cfg_write(bus, dev, fn, BR_PREF_BASE_HI, 0xffffffffU, 4);
}

/*
 * What is below 4GB goes through the bridge's memory window, whose
 * registers have no more bits. What is above can only go through the
 * prefetchable one; a PCI Express port forwards a request on its address
 * alone, so a function's other windows work there too.
 */
LOCAL void br_open( CONST T_PCIDEV *b, UD base, UD limit )
{
	UW	w = ( ( (UW)base >> 16 ) & 0xfff0 ) | ( (UW)limit & 0xfff00000U );

	if ( ( limit >> 32 ) == 0 ) {
		ts_pcie_cfg_write(b->bus, b->dev, b->fn, BR_MEM_BASE, w, 4);
		return;
	}
	if ( ( ts_pcie_cfg_read(b->bus, b->dev, b->fn, BR_PREF_BASE, 2) & 0xf ) != 1 ) {
		DLOG(SYS, (UB *)"pcie: bridge %x:%02x.%x has no 64 bit window for %lx\n", b->bus, b->dev, b->fn, base);
	}
	ts_pcie_cfg_write(b->bus, b->dev, b->fn, BR_PREF_BASE_HI, (UW)( base >> 32 ), 4);
	ts_pcie_cfg_write(b->bus, b->dev, b->fn, BR_PREF_LIMIT_HI, (UW)( limit >> 32 ), 4);
	ts_pcie_cfg_write(b->bus, b->dev, b->fn, BR_PREF_BASE, w, 4);
}

/* The functions of a segment's bus into the table, and the bridges' buses numbered from *p_next */
LOCAL void seg_walk( CONST T_PCIDOMAIN *g, UINT seg, UINT bus, UINT *p_next )
{
	UINT	dev, fn, sub, full = PCI_BUS_IN(seg, bus);
	UW	id;
	T_PCIDEV *d;
	INT	i, nx;

	for ( dev = 0; dev < 32; dev++ ) {
		for ( fn = 0; fn < 8; fn++ ) {
			id = ts_pcie_cfg_read(full, dev, fn, PCI_VENDOR_ID, 4);
			if ( ( id & 0xffff ) == 0xffff || id == 0 ) {
				if ( fn == 0 ) break;
				continue;
			}
			if ( !knl_pci_room() ) return;
			d = &knl_pci_dev[knl_pci_ndev];
			knl_memset(d, 0, sizeof(*d));
			d->vendor = (UH)( id & 0xffff );
			d->device = (UH)( id >> 16 );
			d->bus = (UH)full;
			d->dev = (UB)dev;
			d->fn = (UB)fn;
			id = ts_pcie_cfg_read(full, dev, fn, PCI_REVISION, 4);
			d->prog_if = (UB)( id >> 8 );
			d->subclass = (UB)( id >> 16 );
			d->class_code = (UB)( id >> 24 );
			d->header = (UB)( ts_pcie_cfg_read(full, dev, fn, PCI_HEADER_TYPE, 1) & PCI_HDR_TYPE_MASK );
			if ( d->header == PCI_HDR_BRIDGE ) {
				knl_pci_ndev++;		/* d is not used past here: the walk below may move the table */
				br_close(full, dev, fn);
				if ( *p_next > g->bus_last ) {
					DLOG(SYS, (UB *)"pcie: no bus number left for the bridge %x:%02x.%x\n", full, dev, fn);
				} else {
					sub = (*p_next)++;
					ts_pcie_cfg_write(full, dev, fn, PCI_PRIMARY_BUS, bus, 1);
					ts_pcie_cfg_write(full, dev, fn, PCI_SECONDARY_BUS, sub, 1);
					ts_pcie_cfg_write(full, dev, fn, PCI_SUBORDINATE_BUS, g->bus_last, 1);
					seg_walk(g, seg, sub, p_next);
					ts_pcie_cfg_write(full, dev, fn, PCI_SUBORDINATE_BUS, *p_next - 1, 1);
				}
			} else {
				for ( i = 0; i < PCI_MAX_BAR; i = nx ) {
					knl_pci_bar_size(d, i, &nx);
				}
				/* the firmware's addresses mean nothing here: every window is placed anew */
				for ( i = 0; i < PCI_MAX_BAR; i++ ) d->bar[i] = 0;
				d->int_pin = (UB)ts_pcie_cfg_read(full, dev, fn, PCI_INT_PIN, 1);
				knl_pci_ndev++;
			}
			if ( fn == 0 && ( ts_pcie_cfg_read(full, dev, 0, PCI_HEADER_TYPE, 1) & PCI_HDR_MULTI ) == 0 ) {
				break;
			}
		}
	}
}

/* The most room a bus and what is behind it can take: its windows with their alignment, the bridges' to the megabyte */
LOCAL UD seg_need( UINT full )
{
	UD	sum = 0;
	UINT	sec;
	INT	i, k;

	for ( i = 0; i < knl_pci_ndev; i++ ) {
		T_PCIDEV	*d = &knl_pci_dev[i];

		if ( d->bus != full ) continue;
		if ( d->header == PCI_HDR_BRIDGE ) {
			sec = ts_pcie_cfg_read(d->bus, d->dev, d->fn, PCI_SECONDARY_BUS, 1);
			if ( sec != 0 ) sum += seg_need(PCI_BUS_IN(PCI_BUS_SEG(full), sec)) + 2 * MB1;
			continue;
		}
		for ( k = 0; k < PCI_MAX_BAR; k++ ) {
			if ( d->bar_is_io[k] == 0 ) sum += d->bar_size[k] * 2;
		}
	}
	return sum;
}

/*
 * The windows on a bus placed from *p_next, the largest first; then each
 * bridge's window around what is behind it. A window with no room stays
 * unusable and is said.
 */
LOCAL void seg_place( UINT full, UD *p_next, UD end )
{
	INT		i, k, bd, bb;
	UD		best, a, first;
	UINT		off, sec;
	T_PCIDEV	*d;

	for (;;) {
		best = 0;
		bd = bb = -1;
		for ( i = 0; i < knl_pci_ndev; i++ ) {
			d = &knl_pci_dev[i];
			if ( d->bus != full || d->header == PCI_HDR_BRIDGE ) continue;
			for ( k = 0; k < PCI_MAX_BAR; k++ ) {
				if ( d->bar_size[k] > best && d->bar[k] == 0 && d->bar_is_io[k] == 0 ) {
					best = d->bar_size[k];
					bd = i;
					bb = k;
				}
			}
		}
		if ( bd < 0 ) break;
		d = &knl_pci_dev[bd];
		off = PCI_BAR0 + (UINT)bb * 4;
		a = ( *p_next + best - 1 ) & ~( best - 1 );
		if ( a + best > end || ( d->bar_is_64[bb] == 0 && ( ( a + best - 1 ) >> 32 ) != 0 ) ) {
			DLOG(SYS, (UB *)"pcie: %x:%02x.%x window %d of %ld KB has no room\n",
				  d->bus, d->dev, d->fn, bb, (D)( best >> 10 ));
			d->bar_size[bb] = 0;
			continue;
		}
		*p_next = a + best;
		ts_pcie_cfg_write(d->bus, d->dev, d->fn, off, (UW)a, 4);
		if ( d->bar_is_64[bb] != 0 ) {
			ts_pcie_cfg_write(d->bus, d->dev, d->fn, off + 4, (UW)( a >> 32 ), 4);
		}
		d->bar[bb] = a;
	}
	for ( i = 0; i < knl_pci_ndev; i++ ) {
		T_PCIDEV	b = knl_pci_dev[i];

		if ( b.bus != full || b.header != PCI_HDR_BRIDGE ) continue;
		sec = ts_pcie_cfg_read(b.bus, b.dev, b.fn, PCI_SECONDARY_BUS, 1);
		if ( sec == 0 ) continue;
		first = *p_next = ( *p_next + MB1 - 1 ) & ~( MB1 - 1 );
		seg_place(PCI_BUS_IN(PCI_BUS_SEG(full), sec), p_next, end);
		*p_next = ( *p_next + MB1 - 1 ) & ~( MB1 - 1 );
		if ( *p_next > first ) br_open(&b, first, *p_next - 1);
	}
}

/*
 * Take in a segment: its host's numbering walked from bus_first, its
 * bridges and functions all given new numbers and windows from the host's
 * ranges (nothing the firmware left is relied on). Each port on the top
 * bus takes, with what is behind it, the first range with room for all
 * of it. Answers how many functions are in the segment.
 */
EXPORT INT knl_pcie_domain_add( T_PCIDOMAIN *g )
{
	INT		first = knl_pci_ndev, i, k;
	UINT		seg, top, next, sec;
	UD		need, base, f;

	if ( pci_ndomain >= (INT)PCI_SEG_LAST ) {
		return E_LIMIT;			/* no number left for a segment */
	}
	if ( pci_ndomain >= pci_domain_cap ) {
		INT		cap = ( pci_domain_cap > 0 ) ? pci_domain_cap * 2 : 4;
		T_PCIDOMAIN	**t = (T_PCIDOMAIN **)Kcalloc((SZ)cap, sizeof(T_PCIDOMAIN *));

		if ( t == NULL ) {
			return E_NOMEM;
		}
		for ( i = 0; i < pci_ndomain; i++ ) t[i] = pci_domain[i];
		__sync_synchronize();
		pci_domain = t;
		pci_domain_cap = cap;
	}
	pci_domain[pci_ndomain] = g;
	__sync_synchronize();		/* the segment before the count that shows it */
	pci_ndomain++;
	seg = (UINT)pci_ndomain;
	top = PCI_BUS_IN(seg, g->bus_first);
	next = g->bus_first + 1;
	seg_walk(g, seg, g->bus_first, &next);

	for ( i = first; i < knl_pci_ndev; i++ ) {
		T_PCIDEV	b = knl_pci_dev[i];

		if ( b.bus != top || b.header != PCI_HDR_BRIDGE ) continue;
		sec = ts_pcie_cfg_read(b.bus, b.dev, b.fn, PCI_SECONDARY_BUS, 1);
		if ( sec == 0 ) continue;
		need = seg_need(PCI_BUS_IN(seg, sec)) + 2 * MB1;
		for ( k = 0; k < g->nrange; k++ ) {
			f = ( g->range_next[k] + MB1 - 1 ) & ~( MB1 - 1 );
			if ( f + need <= g->range_end[k] ) break;
		}
		if ( k >= g->nrange ) {
			DLOG(SYS, (UB *)"pcie: no range of the segment has %ld KB for what is behind %x:%02x.%x\n",
				  (D)( need >> 10 ), b.bus, b.dev, b.fn);
			continue;
		}
		base = f;
		seg_place(PCI_BUS_IN(seg, sec), &base, g->range_end[k]);
		base = ( base + MB1 - 1 ) & ~( MB1 - 1 );
		if ( base > f ) br_open(&b, f, base - 1);
		g->range_next[k] = base;
	}
	/* functions on the top bus itself, with no port above them, from the first range */
	if ( g->nrange > 0 ) {
		seg_place(top, &g->range_next[0], g->range_end[0]);
	}
	for ( i = first; i < knl_pci_ndev; i++ ) {
		T_PCIDEV	*d = &knl_pci_dev[i];

		DLOG(SYS, (UB *)"TessronOS: pci %x:%d.%d %04x:%04x class %02x.%02x.%02x, first window %lx\n",
			  d->bus, d->dev, d->fn, d->vendor, d->device,
			  d->class_code, d->subclass, d->prog_if, d->bar[0]);
	}
	return knl_pci_ndev - first;
}

/* Whether this function is the host of a segment: what is behind it needs it awake */
EXPORT BOOL knl_pcie_is_domain_host( CONST T_PCIDEV *dev )
{
	INT	i;

	for ( i = 0; dev != NULL && i < pci_ndomain; i++ ) {
		if ( pci_domain[i]->host_bus == dev->bus && pci_domain[i]->host_dev == dev->dev
		  && pci_domain[i]->host_fn == dev->fn ) {
			return TRUE;
		}
	}
	return FALSE;
}

/*
 * In a function's interrupt handler, before it looks at what the function
 * wrote to memory: a host whose messages can pass the function's writes
 * has a register of the function read first. Nothing for any other.
 */
EXPORT void ts_pcie_irq_sync( CONST T_PCIDEV *dev )
{
	T_PCIDOMAIN	*g;

	if ( dev == NULL || PCI_BUS_SEG(dev->bus) == 0 ) {
		return;
	}
	g = domain_of(dev->bus);
	if ( g != NULL && g->read_before_handler ) {
		(void)ts_pcie_cfg_read(dev->bus, dev->dev, dev->fn, PCI_VENDOR_ID, 2);
	}
}

#ifdef USE_KTEST
/*
 * For the tests (the start-up setting pcifake=amd): the table says the
 * functions of the kinds a PC with an AMD processor has are AMD's, so
 * that what a driver decides from the identity is gone through here
 */
EXPORT void knl_pcie_fake_amd( void )
{
	INT	i;

	for ( i = 0; i < knl_pci_ndev; i++ ) {
		T_PCIDEV	*d = &knl_pci_dev[i];
		UW		c = ( (UW)d->class_code << 16 ) | ( (UW)d->subclass << 8 ) | d->prog_if;
		UH		id = 0;

		if ( c == 0x0c0330 ) id = 0x149c;		/* xHCI */
		else if ( c == 0x010802 ) id = 0x1480;		/* an NVMe controller of its own */
		else if ( ( c >> 8 ) == 0x0403 ) id = 0x1487;	/* HD Audio */
		else if ( ( c >> 8 ) == 0x0805 ) id = 0x7813;	/* SD host */
		else if ( ( c >> 8 ) == 0x0106 ) id = 0x7901;	/* AHCI */
		else if ( ( c >> 8 ) == 0x0600 ) id = 0x1480;	/* the host bridge */
		else if ( ( c >> 8 ) == 0x0300 ) id = 0;	/* the screen keeps its identity: GOP */
		if ( id != 0 ) {
			DLOG(SYS, (UB *)"pcifake: %02x:%02x.%x %04x:%04x is 1022:%04x from here\n", d->bus, d->dev, d->fn,
				  d->vendor, d->device, id);
			d->vendor = 0x1022;
			d->device = id;
		}
	}
}

/* A function taken off the table: a test shows it again behind a segment of its own */
EXPORT void knl_pcie_hide( UINT bus, UINT dev, UINT fn )
{
	INT	i;

	for ( i = 0; i < knl_pci_ndev; i++ ) {
		if ( knl_pci_dev[i].bus == bus && knl_pci_dev[i].dev == dev && knl_pci_dev[i].fn == fn ) {
			for ( ; i < knl_pci_ndev - 1; i++ ) knl_pci_dev[i] = knl_pci_dev[i + 1];
			knl_pci_ndev--;
			return;
		}
	}
}
#endif

/* ---------------------------------------------------------------- lines */

/*
 * The line of a function on a PC: the GSI the _PRT tables name for it,
 * found by the path of bridges from the root bus down to it. A line that
 * a handler or another function already has is not taken: the drivers'
 * handlers each serve their own card only.
 */
LOCAL UINT intx_line( CONST T_PCIDEV *d, char *how, INT max )
{
	UB	dv[8], fn[8], rdv[8], rfn[8];
	UINT	bus = d->bus, v;
	INT	n = 0, i, k;
	int	gsi;

	if ( d->int_pin < 1 || d->int_pin > 4 ) {
		tm_sprintf((UB *)how, (UB *)"no line pin");
		return 0;
	}
	if ( PCI_BUS_SEG(d->bus) != 0 ) {
		tm_sprintf((UB *)how, (UB *)"no line behind its segment's host");
		return 0;
	}
	if ( !knl_acpica_ready() ) {
		tm_sprintf((UB *)how, (UB *)"no ACPI interpreter");
		return 0;
	}
	rdv[n] = d->dev;
	rfn[n] = d->fn;
	n++;
	while ( n < 8 ) {
		for ( i = 0; i < knl_pci_ndev; i++ ) {
			if ( knl_pci_dev[i].header == PCI_HDR_BRIDGE
			  && ts_pcie_cfg_read(knl_pci_dev[i].bus, knl_pci_dev[i].dev, knl_pci_dev[i].fn, PCI_SECONDARY_BUS, 1) == bus ) {
				break;
			}
		}
		if ( i >= knl_pci_ndev ) break;		/* bus is a root bus */
		rdv[n] = knl_pci_dev[i].dev;
		rfn[n] = knl_pci_dev[i].fn;
		n++;
		bus = knl_pci_dev[i].bus;
	}
	for ( k = 0; k < n; k++ ) {
		dv[k] = rdv[n - 1 - k];
		fn[k] = rfn[n - 1 - k];
	}
	gsi = knl_acpica_pci_gsi(bus, dv, fn, n, d->int_pin, how, max);
	if ( gsi < 0 ) return 0;
	if ( gsi >= INTVEC_GSI_NUM ) {
		tm_sprintf((UB *)how + knl_strlen((char *)how), (UB *)", GSI %d beyond those served", gsi);
		return 0;
	}
	v = INTVEC_GSI(gsi);
	if ( knl_pci_line_taken(v) || knl_int_in_use(v) ) {
		tm_sprintf((UB *)how + knl_strlen((char *)how), (UB *)", GSI %d already in use", gsi);
		return 0;
	}
	tm_sprintf((UB *)how + knl_strlen((char *)how), (UB *)", GSI %d", gsi);
	SetIntMode(v, IM_LEVEL | IM_LOW);		/* a PCI line: level, active low */
	return v;
}

/*
 * For trying out a driver's order of setting up its interrupt: with
 * "msiearly" in the start-up settings (cmdline.txt), each message
 * interrupt is raised once on the processor it goes to as soon as it is
 * enabled, as a function the firmware left with an interrupt pending
 * does, before the driver has defined the handler. The interrupt is
 * expected to be dropped (exc_hdl.c, Default_Handler) and the device
 * to work all the same.
 */
LOCAL BOOL msi_early_asked( void )
{
	CONST char	*c = knl_bootinfo->cmdline, *w = "msiearly";
	INT		k;

	for ( ; *c != '\0'; c++ ) {
		if ( c != knl_bootinfo->cmdline && c[-1] != ' ' ) continue;
		for ( k = 0; w[k] != '\0' && c[k] == w[k]; k++ ) ;
		if ( w[k] == '\0' && ( c[k] == '\0' || c[k] == ' ' ) ) return TRUE;
	}
	return FALSE;
}

LOCAL void msi_early( UINT intno )
{
	UW	apic;
	UINT	s;

	if ( !msi_early_asked() ) {
		return;
	}
	apic = knl_msi_apic(intno);
	DLOG(SYS, (UB *)"pcie: interrupt %d raised before its handler is defined, on the APIC ID %d (msiearly)\n",
		  intno, apic);
	s = disint();			/* the two halves of the command register written together */
	knl_apic_send(apic, intno, APIC_DM_FIXED);
	enaint(s);
}

/* ---------------------------------------------------------------- */

EXPORT CONST T_PCIHOST	knl_pcihost = {
	.fw_placed	= TRUE,
	.intx		= intx_line,
	.msix		= knl_pci_msix_put,
	.msg		= msg_for,
	.msg_note	= msix_note,
	.msi_plain	= ts_pcie_msi_plain_alloc,
	.msg_made	= msi_early,
};
