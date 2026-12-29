/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_bkdata.h
 *	The files of ktest_btbk_data.S more than one group reads: a volume
 *	of a backup and a picture, each from its name to its _end
 */

#ifndef _KTEST_BKDATA_H_
#define _KTEST_BKDATA_H_

#include <tk/tkernel.h>

IMPORT CONST UB kt_bk_vol[], kt_bk_vol_end[];
IMPORT CONST UB kt_bk_png[], kt_bk_png_end[];

#endif /* _KTEST_BKDATA_H_ */
