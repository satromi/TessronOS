/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ecam.h
 *	Configuration space as one flat window (PCIE_ECAM_BASE, sysdef.h):
 *	bus, device and function are packed above the offset
 */

#ifndef _PCI_ECAM_H_
#define _PCI_ECAM_H_

Inline UBINT knl_ecam_addr( UINT bus, UINT dev, UINT fn, UINT off )
{
	return PCIE_ECAM_BASE + ((UBINT)bus << 20) + ((UBINT)dev << 15)
			      + ((UBINT)fn << 12) + (UBINT)(off & 0xfff);
}

Inline UW knl_ecam_rd( UINT bus, UINT dev, UINT fn, UINT off, INT width )
{
	UBINT	a = knl_ecam_addr(bus, dev, fn, off);

	switch ( width ) {
	case 1:		return (UW)(*(volatile UB *)a);
	case 2:		return (UW)(*(volatile UH *)a);
	default:	return *(volatile UW *)a;
	}
}

Inline void knl_ecam_wr( UINT bus, UINT dev, UINT fn, UINT off, UW val, INT width )
{
	UBINT	a = knl_ecam_addr(bus, dev, fn, off);

	switch ( width ) {
	case 1:		*(volatile UB *)a = (UB)val;  break;
	case 2:		*(volatile UH *)a = (UH)val;  break;
	default:	*(volatile UW *)a = val;      break;
	}
	DeviceBarrier();
}

#endif /* _PCI_ECAM_H_ */
