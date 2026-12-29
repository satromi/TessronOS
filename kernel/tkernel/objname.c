/*
 *----------------------------------------------------------------------
 *    micro T-Kernel 3.00.00
 *
 *    Copyright (C) 2006-2019 by Ken Sakamura.
 *    This software is distributed under the T-License 2.1.
 *----------------------------------------------------------------------
 *
 *    Released by TRON Forum(http://www.tron.org) at 2019/12/11.
 *
 *----------------------------------------------------------------------
 */

/*
 *	objname.c
 *	Object name support
 */

#include "kernel.h"

#if USE_DBGSPT

#if USE_OBJECT_NAME
LOCAL ER knl_object_getname( UINT objtype, ID objid, UB **name)
{
	ER	ercd;

	switch (objtype) {
	  case TN_TSK:
		{
			ercd = knl_task_getname(objid, name);
			break;
		}

#if USE_SEMAPHORE
	  case TN_SEM:
		{
			ercd = knl_semaphore_getname(objid, name);
			break;
		}
#endif

#if USE_EVENTFLAG
	  case TN_FLG:
		{
			ercd = knl_eventflag_getname(objid, name);
			break;
		}
#endif

#if USE_MAILBOX
	  case TN_MBX:
		{
			ercd = knl_mailbox_getname(objid, name);
			break;
		}
#endif

#if USE_MESSAGEBUFFER
	  case TN_MBF:
		{
			ercd = knl_messagebuffer_getname(objid, name);
			break;
		}
#endif

#if USE_LEGACY_API && USE_RENDEZVOUS
	  case TN_POR:
		{
			ercd = knl_rendezvous_getname(objid, name);
			break;
		}
#endif

#if USE_MUTEX
	  case TN_MTX:
		{
			ercd = knl_mutex_getname(objid, name);
			break;
		}
#endif

#if USE_MEMORYPOOL
	  case TN_MPL:
		{
			ercd = knl_memorypool_getname(objid, name);
			break;
		}
#endif

#if USE_FIX_MEMORYPOOL
	  case TN_MPF:
		{
			ercd = knl_fix_memorypool_getname(objid, name);
			break;
		}
#endif

#if USE_CYCLICHANDLER
	  case TN_CYC:
		{
			ercd = knl_cyclichandler_getname(objid, name);
			break;
		}
#endif

#if USE_ALARMHANDLER
	  case TN_ALM:
		{
			ercd = knl_alarmhandler_getname(objid, name);
			break;
		}
#endif

	  default:
		ercd = E_PAR;

	}

	return ercd;
}
#endif /* USE_OBJECT_NAME */


SYSCALL ER td_ref_dsname( UINT type, ID id, UB *dsname )
{
#if USE_OBJECT_NAME
	UB	*name_cb;
	ER	ercd;

	ercd = knl_object_getname(type, id, &name_cb);
	if (ercd == E_OK) {
		knl_strncpy((char*)dsname, (char*)name_cb, OBJECT_NAME_LENGTH);
	}

	return ercd;
#else
	return E_NOSPT;
#endif /* USE_OBJECT_NAME */
}


SYSCALL ER td_set_dsname( UINT type, ID id, CONST UB *dsname )
{
#if USE_OBJECT_NAME
	UB	*name_cb;
	ER	ercd;

	ercd = knl_object_getname(type, id, &name_cb);
	if (ercd == E_OK) {
		knl_strncpy((char*)name_cb, (char*)dsname, OBJECT_NAME_LENGTH);
	}

	return ercd;
#else
	return E_NOSPT;
#endif /* USE_OBJECT_NAME */
}

#endif /* USE_DBGSPT */
