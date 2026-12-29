/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	pcie.c
 *	PCI Express host bridge (design 4.6, 10.4).
 *
 *	Configuration space is the enhanced kind: a megabyte per bus, so the
 *	address of a register is the base of the space plus the bus, device,
 *	function and offset packed into one number. It is ordinary device
 *	memory, which is why no port instructions appear anywhere here. How
 *	it is reached is the machine's: a flat window, or an opening of its
 *	own (knl_pcie_cfg_in and knl_pcie_cfg_out).
 *
 *	A kernel that starts without firmware finds cards whose base address
 *	registers hold nothing: no one has said where their windows live. So
 *	the walk hands them out, taking each in turn from the range the board
 *	set aside for the bus. A window is given an address that is a whole
 *	multiple of its own size, which is what the registers require.
 *
 *	Bridges are walked through: the buses behind one are numbered as they
 *	are found and the numbers written into the bridge, so a card two
 *	levels down is reached like any other.
 *
 *	What a machine has of its own is in its knl_pcihost (pcie_int.h).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/pcie.h>
#include "sysdepend.h"
#include "pcie_int.h"
#include <ts/dlog.h>

/*
 * The table of the functions found. How many there are is the machine's: a
 * PC's chipset alone has more than a board's bus, and the bus is walked in
 * order, so that a table that filled up would lose what is walked last. It
 * starts in the kernel's data, for a board that walks its bus early, and
 * is made twice as large from the allocator when it fills.
 */
#define PCI_DEV_FIRST	32

LOCAL T_PCIDEV	pci_first[PCI_DEV_FIRST];
EXPORT T_PCIDEV	*knl_pci_dev = pci_first;
LOCAL INT	pci_cap = PCI_DEV_FIRST;
EXPORT INT	knl_pci_ndev = 0;
LOCAL INT	pci_left = 0;		/* functions no memory could be had for */
LOCAL UD	mmio_next = 0;		/* the next address to hand out */
LOCAL UD	mmio_end = 0;
LOCAL UB	bus_next = 0;		/* the next bus number to give a bridge */

/* ---------------------------------------------------------------- config */

EXPORT UW ts_pcie_cfg_read( UINT bus, UINT dev, UINT fn, UINT off, INT width )
{
	return knl_pcie_cfg_in(bus, dev, fn, off, width);
}

EXPORT void ts_pcie_cfg_write( UINT bus, UINT dev, UINT fn, UINT off,
			       UW val, INT width )
{
	knl_pcie_cfg_out(bus, dev, fn, off, val, width);
}

/* ---------------------------------------------------------------- windows */

/*
 * Give a window an address. It has to start at a whole multiple of its
 * own size, so the running mark is pushed up to one first.
 */
LOCAL UD mmio_take( UD size )
{
	UD	a = mmio_next;

	if ( size == 0 ) {
		return 0;
	}
	a = (a + size - 1) & ~(size - 1);
	if ( a + size > mmio_end ) {
		return 0;			/* the bus has run out of room */
	}
	mmio_next = a + size;

	return a;
}

/*
 * Find out how big a window is. Nothing is placed yet: where each one
 * goes is decided once every size is known, because a window has to
 * start at a whole multiple of its own size, and placing the large ones
 * first leaves no gap that only a small one could have filled.
 */
EXPORT void knl_pci_bar_size( T_PCIDEV *d, INT i, INT *p_next )
{
	UINT	off = PCI_BAR0 + (UINT)i * 4;
	UW	orig, mask, cmd;
	UD	size;
	BOOL	is64 = FALSE;

	*p_next = i + 1;

	cmd = ts_pcie_cfg_read(d->bus, d->dev, d->fn, PCI_COMMAND, 2);
	ts_pcie_cfg_write(d->bus, d->dev, d->fn, PCI_COMMAND,
			  cmd & ~(PCI_CMD_IO | PCI_CMD_MEMORY), 2);

	orig = ts_pcie_cfg_read(d->bus, d->dev, d->fn, off, 4);
	ts_pcie_cfg_write(d->bus, d->dev, d->fn, off, 0xFFFFFFFFU, 4);
	mask = ts_pcie_cfg_read(d->bus, d->dev, d->fn, off, 4);
	ts_pcie_cfg_write(d->bus, d->dev, d->fn, off, orig, 4);

	if ( mask == 0 || mask == 0xFFFFFFFFU ) {
		ts_pcie_cfg_write(d->bus, d->dev, d->fn, PCI_COMMAND, cmd, 2);
		return;				/* this one is not there */
	}

	if ( (mask & PCI_BAR_IO) != 0 ) {
		d->bar_is_io[i] = 1;
		size = (UD)(~(mask & ~0x3U) + 1) & 0xffffU;
	} else {
		is64 = ( (mask & PCI_BAR_TYPE_MASK) == PCI_BAR_TYPE_64 );
		size = (UD)(~(mask & ~0xFU) + 1) & 0xFFFFFFFFU;
		if ( is64 ) {
			UW	hi_orig, hi_mask;

			hi_orig = ts_pcie_cfg_read(d->bus, d->dev, d->fn, off + 4, 4);
			ts_pcie_cfg_write(d->bus, d->dev, d->fn, off + 4, 0xFFFFFFFFU, 4);
			hi_mask = ts_pcie_cfg_read(d->bus, d->dev, d->fn, off + 4, 4);
			ts_pcie_cfg_write(d->bus, d->dev, d->fn, off + 4, hi_orig, 4);
			if ( hi_mask != 0xFFFFFFFFU && hi_mask != 0 ) {
				size |= ((UD)~hi_mask + 1) << 32;
			}
			*p_next = i + 2;	/* it takes two registers */
			d->bar_is_64[i] = 1;
			if ( knl_pcihost.fw_placed ) {
				d->bar[i] = (UD)hi_orig << 32;
			}
		}
	}
	d->bar_size[i] = size;
	if ( knl_pcihost.fw_placed ) {
		/*
		 * The firmware gave every window its address, and keeps using some
		 * of them (the screen it set up): they stay where they are
		 */
		d->bar[i] |= ( d->bar_is_io[i] != 0 ) ? (UD)( orig & ~0x3U ) : (UD)( orig & ~0xFU );
	}

	ts_pcie_cfg_write(d->bus, d->dev, d->fn, PCI_COMMAND, cmd, 2);
}

/*
 * Hand every window an address, the largest first. Only what lies below
 * 4GB is given out: above it is outside the part of the machine the
 * kernel maps, and every card that matters here asks for less.
 */
LOCAL void bars_place( void )
{
	T_PCIDEV	*d;
	UD		best, addr;
	INT		i, k, bd, bb;
	UINT		off;

	for (;;) {
		best = 0;
		bd = -1;
		bb = -1;
		for ( i = 0; i < knl_pci_ndev; i++ ) {
			for ( k = 0; k < PCI_MAX_BAR; k++ ) {
				if ( knl_pci_dev[i].bar_size[k] == 0
				  || knl_pci_dev[i].bar[k] != 0
				  || knl_pci_dev[i].bar_is_io[k] != 0 ) {
					continue;
				}
				if ( knl_pci_dev[i].bar_size[k] > best ) {
					best = knl_pci_dev[i].bar_size[k];
					bd = i;
					bb = k;
				}
			}
		}
		if ( bd < 0 ) {
			break;			/* every one of them has a place */
		}
		d = &knl_pci_dev[bd];
		addr = mmio_take(best);
		if ( addr == 0 ) {
			d->bar_size[bb] = 0;	/* no room: it stays unusable */
			continue;
		}
		off = PCI_BAR0 + (UINT)bb * 4;
		ts_pcie_cfg_write(d->bus, d->dev, d->fn, off, (UW)addr, 4);
		if ( d->bar_is_64[bb] != 0 ) {
			ts_pcie_cfg_write(d->bus, d->dev, d->fn, off + 4,
					  (UW)(addr >> 32), 4);
		}
		d->bar[bb] = addr;
	}
}

/* ---------------------------------------------------------------- walking */

LOCAL void bus_scan( UINT bus );

/* Room for one more function: whether there is */
EXPORT BOOL knl_pci_room( void )
{
	T_PCIDEV	*n;

	if ( knl_pci_ndev < pci_cap ) {
		return TRUE;
	}
	n = (T_PCIDEV *)Kmalloc((SZ)pci_cap * 2 * (SZ)sizeof(T_PCIDEV));
	if ( n == NULL ) {
		pci_left++;
		return FALSE;
	}
	knl_memcpy(n, knl_pci_dev, (SZ)knl_pci_ndev * (SZ)sizeof(T_PCIDEV));
	if ( knl_pci_dev != pci_first ) {
		Kfree(knl_pci_dev);
	}
	knl_pci_dev = n;
	pci_cap *= 2;
	return TRUE;
}

/*
 * Take in one function: what it is, where its windows are, and which
 * line it raises.
 */
LOCAL void func_add( UINT bus, UINT dev, UINT fn, UW id )
{
	T_PCIDEV	*d;
	UW		cls;
	INT		i, next;

	if ( !knl_pci_room() ) {
		return;
	}
	d = &knl_pci_dev[knl_pci_ndev];
	knl_memset(d, 0, sizeof(*d));

	d->vendor = (UH)(id & 0xffff);
	d->device = (UH)(id >> 16);
	d->bus = (UH)bus;
	d->dev = (UB)dev;
	d->fn  = (UB)fn;

	cls = ts_pcie_cfg_read(bus, dev, fn, PCI_REVISION, 4);
	d->prog_if    = (UB)(cls >> 8);
	d->subclass   = (UB)(cls >> 16);
	d->class_code = (UB)(cls >> 24);
	d->header = (UB)(ts_pcie_cfg_read(bus, dev, fn, PCI_HEADER_TYPE, 1)
			 & PCI_HDR_TYPE_MASK);

	if ( d->header == PCI_HDR_BRIDGE ) {
		UINT	sub;

		knl_pci_ndev++;		/* d is not used past here: the walk below may move the table */
		if ( knl_pcihost.fw_placed ) {
			/* the firmware numbered the buses too: the one behind it is walked as it is */
			sub = ts_pcie_cfg_read(bus, dev, fn, PCI_SECONDARY_BUS, 1);
			if ( sub > bus && sub <= 0xff ) {
				bus_scan(sub);
			}
			return;
		}

		/* the bus behind it is numbered before it is walked */
		sub = ++bus_next;
		ts_pcie_cfg_write(bus, dev, fn, PCI_PRIMARY_BUS, (UW)bus, 1);
		ts_pcie_cfg_write(bus, dev, fn, PCI_SECONDARY_BUS, (UW)sub, 1);
		ts_pcie_cfg_write(bus, dev, fn, PCI_SUBORDINATE_BUS, 0xff, 1);
		bus_scan(sub);
		ts_pcie_cfg_write(bus, dev, fn, PCI_SUBORDINATE_BUS,
				  (UW)bus_next, 1);
		return;
	}

	for ( i = 0; i < PCI_MAX_BAR; i = next ) {
		knl_pci_bar_size(d, i, &next);
	}

	d->int_pin = (UB)ts_pcie_cfg_read(bus, dev, fn, PCI_INT_PIN, 1);
	if ( knl_pcihost.inta != 0 && d->int_pin >= 1 && d->int_pin <= 4 ) {
		/*
		 * The four lines of a slot are wired one place along for
		 * each slot, so that four cards in a row do not all end up
		 * on the same one.
		 */
		d->intno = knl_pcihost.inta
			 + ((dev + (UINT)d->int_pin - 1) % 4);
	}

	knl_pci_ndev++;
}

LOCAL void bus_scan( UINT bus )
{
	UINT	dev, fn;
	UW	id;
	UB	hdr;

	for ( dev = 0; dev < 32; dev++ ) {
		for ( fn = 0; fn < 8; fn++ ) {
			id = ts_pcie_cfg_read(bus, dev, fn, PCI_VENDOR_ID, 4);
			if ( (id & 0xffff) == 0xffff || id == 0 ) {
				if ( fn == 0 ) {
					break;	/* nothing in this slot at all */
				}
				continue;
			}
			func_add(bus, dev, fn, id);

			if ( fn == 0 ) {
				hdr = (UB)ts_pcie_cfg_read(bus, dev, 0,
							   PCI_HEADER_TYPE, 1);
				if ( (hdr & PCI_HDR_MULTI) == 0 ) {
					break;	/* it has only the one */
				}
			}
		}
	}
}

/* ---------------------------------------------------------------- interface */

EXPORT INT ts_pcie_count( void )
{
	return knl_pci_ndev;
}

EXPORT ER ts_pcie_get( INT index, T_PCIDEV *dev )
{
	if ( dev == NULL || index < 0 || index >= knl_pci_ndev ) {
		return E_PAR;
	}
	*dev = knl_pci_dev[index];

	return E_OK;
}

EXPORT ER ts_pcie_find( UINT class_code, UINT subclass, UINT prog_if,
			INT index, T_PCIDEV *dev )
{
	INT	i, k = 0;

	if ( dev == NULL || index < 0 ) {
		return E_PAR;
	}
	for ( i = 0; i < knl_pci_ndev; i++ ) {
		if ( knl_pci_dev[i].class_code != (UB)class_code ) {
			continue;
		}
		if ( subclass != 0xff && knl_pci_dev[i].subclass != (UB)subclass ) {
			continue;
		}
		if ( prog_if != 0xff && knl_pci_dev[i].prog_if != (UB)prog_if ) {
			continue;
		}
		if ( k++ == index ) {
			*dev = knl_pci_dev[i];
			return E_OK;
		}
	}

	return E_NOEXS;
}

/*
 * Every bridge between the host and a card made to pass the card's
 * memory reads and writes upstream. A bridge whose bus master bit is off
 * stops both the card's DMA and its message interrupts, which are writes
 * too; firmware leaves it off on ports it did not use itself. Only the
 * path to a card a driver enables is opened, so that a port with nothing
 * in use behind it (a Thunderbolt port) passes no DMA. Says what it
 * changed.
 */
LOCAL void upstream( CONST T_PCIDEV *dev )
{
	INT	i, depth;
	UINT	bus, sec;
	UW	cmd, want;
	BOOL	found;

	if ( dev == NULL ) {
		return;
	}
	bus = dev->bus;
	for ( depth = 0; bus != 0 && depth < 8; depth++ ) {
		found = FALSE;
		for ( i = 0; i < knl_pci_ndev; i++ ) {
			T_PCIDEV	*b = &knl_pci_dev[i];

			if ( b->header != PCI_HDR_BRIDGE ) continue;
			sec = ts_pcie_cfg_read(b->bus, b->dev, b->fn, PCI_SECONDARY_BUS, 1);
			if ( sec != bus ) continue;
			cmd = ts_pcie_cfg_read(b->bus, b->dev, b->fn, PCI_COMMAND, 2);
			want = cmd | PCI_CMD_MEMORY | PCI_CMD_MASTER;
			if ( want != cmd ) {
				ts_pcie_cfg_write(b->bus, b->dev, b->fn, PCI_COMMAND, want, 2);
			}
			DLOG(SYS, (UB *)"pcie: bridge %02x:%02x.%x above %02x:%02x.%x: command %04x%s%04x\n",
				  b->bus, b->dev, b->fn, dev->bus, dev->dev, dev->fn, (UINT)cmd,
				  ( want != cmd ) ? " -> " : ", kept as ",
				  (UINT)ts_pcie_cfg_read(b->bus, b->dev, b->fn, PCI_COMMAND, 2));
			bus = b->bus;
			found = TRUE;
			break;
		}
		if ( !found ) break;
	}
}

/*
 * Let it answer on its windows and fetch memory for itself, and the
 * bridges above it pass what it fetches. The line is left on: firmware
 * that meant to use messages can leave it switched off, and then nothing
 * the card raises ever arrives.
 */
EXPORT ER ts_pcie_enable( CONST T_PCIDEV *dev )
{
	UW	cmd;

	if ( dev == NULL ) {
		return E_PAR;
	}
	upstream(dev);
	cmd = ts_pcie_cfg_read(dev->bus, dev->dev, dev->fn, PCI_COMMAND, 2);
	cmd |= PCI_CMD_MEMORY | PCI_CMD_MASTER;
	cmd &= ~PCI_CMD_INTX_OFF;
	ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, PCI_COMMAND, cmd, 2);

	/* a cache line length of zero stops some cards from burst reading */
	if ( ts_pcie_cfg_read(dev->bus, dev->dev, dev->fn, PCI_CACHE_LINE, 1) == 0 ) {
		ts_pcie_cfg_write(dev->bus, dev->dev, dev->fn, PCI_CACHE_LINE,
				  64 / 4, 1);
	}

	return E_OK;
}

EXPORT UBINT ts_pcie_bar_base( CONST T_PCIDEV *dev, INT bar )
{
	if ( dev == NULL || bar < 0 || bar >= PCI_MAX_BAR ) {
		return 0;
	}
	if ( dev->bar[bar] == 0 || dev->bar_is_io[bar] != 0 ) {
		return 0;
	}

	/* the outbound window may put the bus's addresses somewhere else for the processor */
	return DEV_BASE(dev->bar[bar] + ( ( knl_pcihost.cpu_offset != NULL ) ? *knl_pcihost.cpu_offset : 0 ));
}

EXPORT UINT ts_pcie_cap_find( CONST T_PCIDEV *dev, UINT cap_id )
{
	UINT	off;
	UW	sts;
	INT	guard;

	if ( dev == NULL ) {
		return 0;
	}
	sts = ts_pcie_cfg_read(dev->bus, dev->dev, dev->fn, PCI_STATUS, 2);
	if ( (sts & 0x0010) == 0 ) {
		return 0;			/* it has no list at all */
	}
	off = ts_pcie_cfg_read(dev->bus, dev->dev, dev->fn, PCI_CAP_PTR, 1) & 0xfc;

	for ( guard = 0; guard < 48 && off >= 0x40; guard++ ) {
		UW	hdr = ts_pcie_cfg_read(dev->bus, dev->dev, dev->fn, off, 2);

		if ( (hdr & 0xff) == cap_id ) {
			return off;
		}
		off = (hdr >> 8) & 0xfc;
	}

	return 0;
}

/* ---------------------------------------------------------------- the interrupt of a function */

EXPORT ER ts_pcie_msi_alloc( CONST T_PCIDEV *dev, UINT *p_intno )
{
	if ( knl_pcihost.msix == NULL ) {
		return E_NOEXS;		/* nowhere to send messages to: the functions use their lines */
	}
	if ( dev == NULL || p_intno == NULL ) {
		return E_PAR;
	}
	return knl_pcihost.msix(dev, 0, p_intno, FALSE);
}

/* What each function was given, for the drivers' records and the tests */
#define IRQ_REC_N	32
LOCAL struct {
	UB	used, dev, fn, kind;
	UH	bus;
	UINT	intno;
} irq_rec[IRQ_REC_N];

EXPORT CONST char *ts_pcie_irq_name( INT kind )
{
	switch ( kind ) {
	case PCI_IRQ_MSIX:	return "MSI-X";
	case PCI_IRQ_MSI:	return "MSI";
	case PCI_IRQ_INTX:	return "INTx";
	default:		return "polled";
	}
}

EXPORT INT ts_pcie_irq_kind( CONST T_PCIDEV *dev, UINT *p_intno )
{
	INT	i;

	for ( i = 0; dev != NULL && i < IRQ_REC_N; i++ ) {
		if ( irq_rec[i].used && irq_rec[i].bus == dev->bus && irq_rec[i].dev == dev->dev
		  && irq_rec[i].fn == dev->fn ) {
			if ( p_intno != NULL ) *p_intno = irq_rec[i].intno;
			return irq_rec[i].kind;
		}
	}
	return E_NOEXS;
}

LOCAL void irq_note( CONST T_PCIDEV *dev, INT kind, UINT intno )
{
	INT	i, f = -1;

	for ( i = 0; i < IRQ_REC_N; i++ ) {
		if ( !irq_rec[i].used ) {
			if ( f < 0 ) f = i;
			continue;
		}
		if ( irq_rec[i].bus == dev->bus && irq_rec[i].dev == dev->dev && irq_rec[i].fn == dev->fn ) {
			f = i;
			break;
		}
	}
	if ( f < 0 ) return;
	irq_rec[f].used = 1;
	irq_rec[f].bus = dev->bus;
	irq_rec[f].dev = dev->dev;
	irq_rec[f].fn = dev->fn;
	irq_rec[f].kind = (UB)kind;
	irq_rec[f].intno = intno;
}

/* Whether a line was given to a function already */
EXPORT BOOL knl_pci_line_taken( UINT intno )
{
	INT	i;

	for ( i = 0; i < IRQ_REC_N; i++ ) {
		if ( irq_rec[i].used && irq_rec[i].kind == PCI_IRQ_INTX && irq_rec[i].intno == intno ) return TRUE;
	}
	return FALSE;
}

/*
 * One interrupt for a function, tried in the order MSI-X, MSI, its line
 * (INTx, only when line is TRUE); the kind it got, *p_intno 0 when
 * there was none (PCI_IRQ_POLL: the driver polls). What was tried is
 * said on the console.
 */
EXPORT INT ts_pcie_irq_alloc( CONST T_PCIDEV *dev, UINT *p_intno, BOOL line )
{
	char	how[200];
	ER	ex, em = E_NOSPT;
	UINT	intno = 0;
	INT	kind = PCI_IRQ_POLL;

	if ( dev == NULL || p_intno == NULL ) {
		return E_PAR;
	}
	how[0] = '\0';
	ex = ts_pcie_msi_alloc(dev, &intno);
	if ( ex >= E_OK ) {
		kind = PCI_IRQ_MSIX;
	}
	if ( kind == PCI_IRQ_POLL && knl_pcihost.msi_plain != NULL ) {
		em = knl_pcihost.msi_plain(dev, &intno);
		if ( em >= E_OK ) kind = PCI_IRQ_MSI;
	}
	if ( kind == PCI_IRQ_POLL ) {
		intno = 0;
		if ( !line ) {
			tm_sprintf((UB *)how, (UB *)"the line not used");
		} else {
			if ( knl_pcihost.intx != NULL ) {
				intno = knl_pcihost.intx(dev, how, (INT)sizeof(how));
			} else {
				intno = dev->intno;
				if ( intno == 0 ) tm_sprintf((UB *)how, (UB *)"no line");
			}
			if ( intno != 0 ) kind = PCI_IRQ_INTX;
		}
	}
	irq_note(dev, kind, intno);
	if ( kind == PCI_IRQ_MSIX ) {
		DLOG(SYS, (UB *)"pcie: %02x:%02x.%d %04x:%04x: interrupt by MSI-X (%d)\n",
			  dev->bus, dev->dev, dev->fn, dev->vendor, dev->device, intno);
	} else {
		/* why the earlier ones were not had: E_NOSPT the function has no such capability */
		DLOG(SYS, (UB *)"pcie: %02x:%02x.%d %04x:%04x: interrupt by %s (%d); MSI-X %d, MSI %d%s%s\n",
			  dev->bus, dev->dev, dev->fn, dev->vendor, dev->device, ts_pcie_irq_name(kind), intno,
			  (INT)ex, ( kind == PCI_IRQ_MSI ) ? E_OK : (INT)em, ( how[0] != '\0' ) ? ", line: " : "", how);
	}
	if ( ( kind == PCI_IRQ_MSIX || kind == PCI_IRQ_MSI ) && knl_pcihost.msg_made != NULL ) {
		knl_pcihost.msg_made(intno);
	}
	*p_intno = intno;
	return kind;
}

/* ---------------------------------------------------------------- start-up */

/*
 * Walk the bus, handing out windows from the range given. A board that
 * had to bring its own controller up calls this once the link is
 * trained; the range is of no use where the firmware placed the windows
 * (knl_pcihost.fw_placed).
 */
EXPORT INT knl_pcie_scan( UD mmio_base, UD mmio_size )
{
	INT	i;

	if ( knl_pci_ndev > 0 ) {
		return knl_pci_ndev;		/* walked once is enough */
	}
	mmio_next = mmio_base;
	mmio_end  = mmio_base + mmio_size;
	bus_next  = 0;

	/* a bridge that is not there reads as all ones */
	if ( ts_pcie_cfg_read(0, 0, 0, PCI_VENDOR_ID, 4) == 0xFFFFFFFFU ) {
		return 0;			/* the machine has no bus */
	}
	bus_scan(0);
	bars_place();

	for ( i = 0; i < knl_pci_ndev; i++ ) {
		T_PCIDEV	*d = &knl_pci_dev[i];

		DLOG(SYS, (UB *)"TessronOS: pci %d:%d.%d %04x:%04x class %02x.%02x.%02x\n",
			  d->bus, d->dev, d->fn, d->vendor, d->device,
			  d->class_code, d->subclass, d->prog_if);
	}
	if ( pci_left > 0 ) {
		DLOG(SYS, (UB *)"TessronOS: pci: no memory for %d more functions: they are left out\n", pci_left);
	}

	return knl_pci_ndev;
}
