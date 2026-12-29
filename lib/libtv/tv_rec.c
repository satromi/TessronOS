/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tv_rec.c
 *	The record of a document written back by its program (ts/tvwin.h)
 */

#include <ts/tvwin.h>
#include <ts/tadlnk.h>
#include <stdlib.h>

/* The volume an object is on, for tad_lnk_vol_fix */
LOCAL ER vol_of( CONST TS_UUID *obj, TS_UUID *p_vol, void *arg )
{
	(void)arg;
	return ob_ref_vid(obj, p_vol, NULL);
}

EXPORT ER tv_rec_write( CONST TS_UUID *u, CONST UB *data, INT len )
{
	TS_UUID	hv, mine;
	UB	*fixed = NULL;
	INT	changed = 0;
	ID	k;
	ER	er;

	if ( ob_ref_vid(u, &hv, &mine) >= E_OK
	  && ( fixed = malloc((size_t)tad_lnk_vol_room(data, (SZ)len)) ) != NULL ) {
		SZ	n = tad_lnk_vol_fix(data, (SZ)len, fixed, &hv, &mine, vol_of, NULL, &changed);

		if ( changed > 0 ) {
			data = fixed;
			len = (INT)n;
		}
	}
	k = ob_opn_obj(u, OB_OP_R | OB_OP_W);
	if ( k <= 0 ) {
		free(fixed);
		return (ER)k;
	}
	/* replaced in one change: a cut in the power leaves the old record or the new one */
	er = ob_rpl_rec(k, 0, data, (SZ)len);
	ob_cls_obj(k);
	free(fixed);
	return er;
}
