/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	svc_gate.c
 *	System call gateway (design 9.7): dispatches 'svc #0' from EL0 tasks
 *	to the kernel functions. Runs on the task's system stack as a quasi
 *	task part with interrupts enabled, so the callee may block.
 *
 *	Every call of a process that takes a pointer -- of every class: tk_,
 *	ts_, dt_, tm_, ob_, fs_, so_, gp_, the drawing and window calls --
 *	goes through a wrapper of its class that first makes sure the
 *	memory lies in the calling process's own pages, writable when
 *	something is to come back in it (knl_prc_user_ok), and answers
 *	E_MACV (EX_FAULT for fs_) otherwise. What the kernel acts on is
 *	copied into its own memory first; a buffer that is only carried
 *	is used where it is, once checked. The calls of the core from a
 *	process are served by svc_tk.c, the processes by svc_ts.c, the
 *	files by svc_fs.c, the clock by svc_dt.c, the objects by obsvc.c,
 *	the sockets by so_prc.c and the GPU by gpu_svc.c. Drawing (dp_) and
 *	the windows (wm_) are of the layer above, which gives its tables as
 *	it starts (knl_svc_regist).
 *
 *	The kernel reaches a process's pages only with the way to them
 *	open (PAN, kernel/sysdepend/cpu/core/armv8a/sysdepend.h): the
 *	wrappers open it with UACCESS, knl_ua_get and knl_ua_put for what
 *	they have made sure of, and nowhere else. A task of the system
 *	process at EL0 is the system's own; its calls run with the way
 *	open, and what it hands is taken as it is.
 *
 *	A call that acts on the whole system needs the right the table of
 *	rights gives it (svc_rights, include/ts/svc.h TSN_RIGHT_*), looked
 *	at here before the call is made.
 */

#include <sys/machine.h>
#include "kernel.h"
#include "sysdepend/sysdepend.h"
#include "sysdepend/cpu_task.h"
#include <tm/tmonitor.h>
#include <ts/svc.h>
#include <ts/bytes.h>
#include <ts/proc.h>
#include <ts/ob.h>
#include <ts/fs.h>
#include "obj/obj.h"
#include "sysman.h"
#include "network/so_int.h"
#include "sysdepend/cpu/cpu_ext.h"
#include "dev/gpu_ext.h"
#include "dev/ser_ext.h"
#include "../../device/usb/usb_ext.h"
#include "lx/lx.h"
#include <ts/sysdef.h>
#include <ts/psx.h>
#include <ts/sbx.h>
#include <ts/dlog.h>
#include <ts/sysnote.h>
#include "svc_gate.h"
#include "svc_int.h"

typedef UBINT (*SVCFN)( UBINT, UBINT, UBINT, UBINT, UBINT, UBINT, UBINT, UBINT );

#ifdef USE_UITEST
EXPORT volatile UD	knl_svc_calls = 0;	/* calls of processes made, for the UI tests (svcstat) */
#endif

#define F(fn)	((FP)(fn))

LOCAL ID svc_sys_cre_tsk( CONST T_CTSK *pk );

LOCAL const FP tk_svc_tbl[TSN_TK_MAX + 1] = {
	[TSN_NUMBER(TSN_TK_CRE_TSK)]	= F(svc_sys_cre_tsk),
	[TSN_NUMBER(TSN_TK_DEL_TSK)]	= F(tk_del_tsk),
	[TSN_NUMBER(TSN_TK_STA_TSK)]	= F(tk_sta_tsk),
	[TSN_NUMBER(TSN_TK_EXT_TSK)]	= F(tk_ext_tsk),
	[TSN_NUMBER(TSN_TK_EXD_TSK)]	= F(tk_exd_tsk),
	[TSN_NUMBER(TSN_TK_TER_TSK)]	= F(tk_ter_tsk),
	[TSN_NUMBER(TSN_TK_DIS_DSP)]	= F(tk_dis_dsp),
	[TSN_NUMBER(TSN_TK_ENA_DSP)]	= F(tk_ena_dsp),
	[TSN_NUMBER(TSN_TK_CHG_PRI)]	= F(tk_chg_pri),
	[TSN_NUMBER(TSN_TK_ROT_RDQ)]	= F(tk_rot_rdq),
	[TSN_NUMBER(TSN_TK_REL_WAI)]	= F(tk_rel_wai),
	[TSN_NUMBER(TSN_TK_GET_TID)]	= F(tk_get_tid),
	[TSN_NUMBER(TSN_TK_REF_TSK)]	= F(tk_ref_tsk),
	[TSN_NUMBER(TSN_TK_SUS_TSK)]	= F(tk_sus_tsk),
	[TSN_NUMBER(TSN_TK_RSM_TSK)]	= F(tk_rsm_tsk),
	[TSN_NUMBER(TSN_TK_FRSM_TSK)]	= F(tk_frsm_tsk),
	[TSN_NUMBER(TSN_TK_SLP_TSK)]	= F(tk_slp_tsk),
	[TSN_NUMBER(TSN_TK_WUP_TSK)]	= F(tk_wup_tsk),
	[TSN_NUMBER(TSN_TK_CAN_WUP)]	= F(tk_can_wup),
	[TSN_NUMBER(TSN_TK_CRE_SEM)]	= F(tk_cre_sem),
	[TSN_NUMBER(TSN_TK_DEL_SEM)]	= F(tk_del_sem),
	[TSN_NUMBER(TSN_TK_SIG_SEM)]	= F(tk_sig_sem),
	[TSN_NUMBER(TSN_TK_WAI_SEM)]	= F(tk_wai_sem),
	[TSN_NUMBER(TSN_TK_REF_SEM)]	= F(tk_ref_sem),
	[TSN_NUMBER(TSN_TK_CRE_FLG)]	= F(tk_cre_flg),
	[TSN_NUMBER(TSN_TK_DEL_FLG)]	= F(tk_del_flg),
	[TSN_NUMBER(TSN_TK_SET_FLG)]	= F(tk_set_flg),
	[TSN_NUMBER(TSN_TK_CLR_FLG)]	= F(tk_clr_flg),
	[TSN_NUMBER(TSN_TK_WAI_FLG)]	= F(tk_wai_flg),
	[TSN_NUMBER(TSN_TK_REF_FLG)]	= F(tk_ref_flg),
	[TSN_NUMBER(TSN_TK_CRE_MBX)]	= F(tk_cre_mbx),
	[TSN_NUMBER(TSN_TK_DEL_MBX)]	= F(tk_del_mbx),
	[TSN_NUMBER(TSN_TK_SND_MBX)]	= F(tk_snd_mbx),
	[TSN_NUMBER(TSN_TK_RCV_MBX)]	= F(tk_rcv_mbx),
	[TSN_NUMBER(TSN_TK_REF_MBX)]	= F(tk_ref_mbx),
	[TSN_NUMBER(TSN_TK_CRE_MTX)]	= F(tk_cre_mtx),
	[TSN_NUMBER(TSN_TK_DEL_MTX)]	= F(tk_del_mtx),
	[TSN_NUMBER(TSN_TK_LOC_MTX)]	= F(tk_loc_mtx),
	[TSN_NUMBER(TSN_TK_UNL_MTX)]	= F(tk_unl_mtx),
	[TSN_NUMBER(TSN_TK_REF_MTX)]	= F(tk_ref_mtx),
	[TSN_NUMBER(TSN_TK_CRE_MBF)]	= F(tk_cre_mbf),
	[TSN_NUMBER(TSN_TK_DEL_MBF)]	= F(tk_del_mbf),
	[TSN_NUMBER(TSN_TK_SND_MBF)]	= F(tk_snd_mbf),
	[TSN_NUMBER(TSN_TK_RCV_MBF)]	= F(tk_rcv_mbf),
	[TSN_NUMBER(TSN_TK_REF_MBF)]	= F(tk_ref_mbf),
	[TSN_NUMBER(TSN_TK_DLY_TSK)]	= F(tk_dly_tsk),
	[TSN_NUMBER(TSN_TK_GET_TIM)]	= F(tk_get_tim),
	[TSN_NUMBER(TSN_TK_SET_TIM)]	= F(tk_set_tim),
	[TSN_NUMBER(TSN_TK_GET_OTM)]	= F(tk_get_otm),
	[TSN_NUMBER(TSN_TK_CRE_CYC)]	= F(tk_cre_cyc),
	[TSN_NUMBER(TSN_TK_DEL_CYC)]	= F(tk_del_cyc),
	[TSN_NUMBER(TSN_TK_STA_CYC)]	= F(tk_sta_cyc),
	[TSN_NUMBER(TSN_TK_STP_CYC)]	= F(tk_stp_cyc),
	[TSN_NUMBER(TSN_TK_REF_CYC)]	= F(tk_ref_cyc),
	[TSN_NUMBER(TSN_TK_CRE_ALM)]	= F(tk_cre_alm),
	[TSN_NUMBER(TSN_TK_DEL_ALM)]	= F(tk_del_alm),
	[TSN_NUMBER(TSN_TK_STA_ALM)]	= F(tk_sta_alm),
	[TSN_NUMBER(TSN_TK_STP_ALM)]	= F(tk_stp_alm),
	[TSN_NUMBER(TSN_TK_REF_ALM)]	= F(tk_ref_alm),
#if USE_TIME_US_API
	[TSN_NUMBER(TSN_TK_SLP_TSK_U)]	= F(tk_slp_tsk_u),
	[TSN_NUMBER(TSN_TK_DLY_TSK_U)]	= F(tk_dly_tsk_u),
	[TSN_NUMBER(TSN_TK_WAI_SEM_U)]	= F(tk_wai_sem_u),
	[TSN_NUMBER(TSN_TK_WAI_FLG_U)]	= F(tk_wai_flg_u),
	[TSN_NUMBER(TSN_TK_RCV_MBX_U)]	= F(tk_rcv_mbx_u),
	[TSN_NUMBER(TSN_TK_LOC_MTX_U)]	= F(tk_loc_mtx_u),
	[TSN_NUMBER(TSN_TK_SND_MBF_U)]	= F(tk_snd_mbf_u),
	[TSN_NUMBER(TSN_TK_RCV_MBF_U)]	= F(tk_rcv_mbf_u),
	[TSN_NUMBER(TSN_TK_CRE_CYC_U)]	= F(tk_cre_cyc_u),
	[TSN_NUMBER(TSN_TK_REF_CYC_U)]	= F(tk_ref_cyc_u),
	[TSN_NUMBER(TSN_TK_STA_ALM_U)]	= F(tk_sta_alm_u),
	[TSN_NUMBER(TSN_TK_REF_ALM_U)]	= F(tk_ref_alm_u),
	[TSN_NUMBER(TSN_TK_SET_TIM_U)]	= F(tk_set_tim_u),
	[TSN_NUMBER(TSN_TK_GET_TIM_U)]	= F(tk_get_tim_u),
	[TSN_NUMBER(TSN_TK_GET_OTM_U)]	= F(tk_get_otm_u),
#endif
	[TSN_NUMBER(TSN_TK_SET_UTC)]	= F(tk_set_utc),
	[TSN_NUMBER(TSN_TK_GET_UTC)]	= F(tk_get_utc),
	[TSN_NUMBER(TSN_TK_GET_PRC)]	= F(tk_get_prc),
	[TSN_NUMBER(TSN_TK_CHG_SLT)]	= F(tk_chg_slt),
	[TSN_NUMBER(TSN_TK_SET_ASP)]	= F(tk_set_asp),
	[TSN_NUMBER(TSN_TK_REF_ASP)]	= F(tk_ref_asp),
};

/*
 * The tables of the classes of the layer above: NULL until given, and a
 * call of such a class is answered then as a number not in use is
 */
LOCAL const FP	*svc_dp_tbl = NULL;
LOCAL const FP	*svc_wm_tbl = NULL;

EXPORT ER knl_svc_regist( UINT cls, const FP *tbl )
{
	switch ( cls ) {
	  case TSN_CLASS_DP:
		__atomic_store_n(&svc_dp_tbl, tbl, __ATOMIC_RELEASE);
		return E_OK;
	  case TSN_CLASS_WM:
		__atomic_store_n(&svc_wm_tbl, tbl, __ATOMIC_RELEASE);
		return E_OK;
	  default:
		return E_PAR;
	}
}

/* Number no of a class given by the layer above, no within its table */
Inline FP svc_reg_fn( const FP **p_tbl, UINT no )
{
	const FP	*tbl = __atomic_load_n(p_tbl, __ATOMIC_ACQUIRE);

	return ( tbl != NULL ) ? tbl[no] : NULL;
}

/*
 * A string of the process's taken into dst (max bytes, the terminator
 * included): EX_FAULT when it is not the process's to read, and
 * EX_NAMETOOLONG when it does not end in time -- a path cut short
 * would name something else.
 */
EXPORT ER knl_svc_cstr( CONST char *src, char *dst, INT max )
{
	INT	i;

	if ( src == NULL ) {
		return EX_INVAL;
	}
	for ( i = 0; i < max; i++ ) {
		if ( ( i == 0 || ( ( (UBINT)( src + i ) ) & ( PAGE_SIZE - 1 ) ) == 0 )
		  && !user_ok(src + i, 1, FALSE) ) {
			return EX_FAULT;
		}
		dst[i] = UACCESS(src[i]);
		if ( dst[i] == '\0' ) {
			return EX_OK;
		}
	}
	return EX_NAMETOOLONG;
}

/*
 * Restricted processes (include/ts/sbx.h, design 5.9): the group of each
 * call. A class is wholly of one group, or of none and then the calls
 * that reach beyond what the process holds are named one by one. A
 * call named with SBX_SELF is the process's still when its first
 * argument (SBX_SELF2: its third) is itself, or (SBX_SELF0) 0, which
 * names the caller there.
 */
#define SBX_CLASSES	( TSN_CLASS_US + 1 )

LOCAL const UB sbx_class[SBX_CLASSES] = {
	[TSN_CLASS_SO]	= TS_SBX_NET,
	[TSN_CLASS_DP]	= TS_SBX_WIN,
	[TSN_CLASS_WM]	= TS_SBX_WIN,
	[TSN_CLASS_GP]	= TS_SBX_GPU,
	[TSN_CLASS_SR]	= TS_SBX_DEV,
	[TSN_CLASS_US]	= TS_SBX_DEV,
};

#define SBX_SELF	1		/* allowed when the first argument is the caller */
#define SBX_SELF0	2		/* or that, or 0 */
#define SBX_SELF2	3		/* when the third is */

typedef struct {
	UW	fncd;
	UB	group;		/* TS_SBX_* */
	UB	self;		/* SBX_SELF*, 0 */
} SBXCALL;

LOCAL const SBXCALL sbx_calls[] = {
	/* other processes */
	{ TSN_TS_SPN_PRC,	TS_SBX_PROC },
	{ TSN_TS_SPN_OBJ,	TS_SBX_PROC },
	{ TSN_TS_TER_PRC,	TS_SBX_PROC, SBX_SELF },
	{ TSN_TS_WAI_PRC,	TS_SBX_PROC },
	{ TSN_TS_WAI_PSX,	TS_SBX_PROC },
	{ TSN_TS_REF_PRC,	TS_SBX_PROC, SBX_SELF0 },
	{ TSN_TS_REF_PSX,	TS_SBX_PROC, SBX_SELF0 },
	{ TSN_TS_KIL_PRC,	TS_SBX_PROC, SBX_SELF },
	{ TSN_TS_SND_MSG,	TS_SBX_PROC, SBX_SELF },
	{ TSN_TS_SET_PGID,	TS_SBX_PROC },
	{ TSN_TS_SET_SID,	TS_SBX_PROC },
	{ TSN_TS_LST_PRC,	TS_SBX_PROC },
	{ TSN_OB_DUP_KEY,	TS_SBX_PROC, SBX_SELF2 },
	/* objects by UUID or name */
	{ TSN_TS_LKP_OBJ,	TS_SBX_OBJ },
	{ TSN_OB_OPN_OBJ,	TS_SBX_OBJ },
	{ TSN_OB_CRE_OBJ,	TS_SBX_OBJ },
	{ TSN_OB_DEL_OBJ,	TS_SBX_OBJ },
	{ TSN_OB_REF_OBJ,	TS_SBX_OBJ },
	{ TSN_OB_LST_OBJ,	TS_SBX_OBJ },
	{ TSN_OB_LNK_OBJ,	TS_SBX_OBJ },
	{ TSN_OB_UNL_OBJ,	TS_SBX_OBJ },
	{ TSN_OB_GET_PRT,	TS_SBX_OBJ },
	{ TSN_OB_SET_PRT,	TS_SBX_OBJ },
	{ TSN_OB_FND_NAM,	TS_SBX_OBJ },
	{ TSN_OB_BEG_TRX,	TS_SBX_OBJ },
	{ TSN_OB_END_TRX,	TS_SBX_OBJ },
	{ TSN_OB_CPY_OBJ,	TS_SBX_OBJ },
	{ TSN_OB_GET_DOM,	TS_SBX_OBJ },
	{ TSN_OB_REF_VOL,	TS_SBX_OBJ },
	{ TSN_OB_FND_LNK,	TS_SBX_OBJ },
	{ TSN_OB_LST_LNK,	TS_SBX_OBJ },
	{ TSN_OB_FND_SYS,	TS_SBX_OBJ },
	{ TSN_OB_ACC_OBJ,	TS_SBX_OBJ },
	{ TSN_OB_XF_REFRESH,	TS_SBX_OBJ },
	{ TSN_OB_XF_CREATE,	TS_SBX_OBJ },
	{ TSN_OB_FND_USR,	TS_SBX_OBJ },
	{ TSN_OB_PUT_USR,	TS_SBX_OBJ },
	{ TSN_OB_REF_VOB,	TS_SBX_OBJ },
	{ TSN_OB_REF_VID,	TS_SBX_OBJ },
	{ TSN_OB_DUP_OBJ,	TS_SBX_OBJ },
	{ TSN_OB_CHK_LST,	TS_SBX_OBJ },
	{ TSN_OB_REF_NAM,	TS_SBX_OBJ },
	{ TSN_OB_REF_OBJ2,	TS_SBX_OBJ },
	{ TSN_OB_CHK_LABEL,	TS_SBX_OBJ },
	{ TSN_OB_REF_TIM,	TS_SBX_OBJ },
	{ TSN_OB_SET_TIM,	TS_SBX_OBJ },
	/* files and folders by path */
	{ TSN_FS_OPEN,		TS_SBX_OBJ },
	{ TSN_FS_STAT,		TS_SBX_OBJ },
	{ TSN_FS_TRUNCATE,	TS_SBX_OBJ },
	{ TSN_FS_MKDIR,		TS_SBX_OBJ },
	{ TSN_FS_RMDIR,		TS_SBX_OBJ },
	{ TSN_FS_UNLINK,	TS_SBX_OBJ },
	{ TSN_FS_RENAME,	TS_SBX_OBJ },
	{ TSN_FS_STATVFS,	TS_SBX_OBJ },
	{ TSN_FS_UTIME,		TS_SBX_OBJ },
	{ TSN_FS_XSTAT,		TS_SBX_OBJ },
	{ TSN_FS_LINK,		TS_SBX_OBJ },
	{ TSN_FS_SYMLINK,	TS_SBX_OBJ },
	{ TSN_FS_READLINK,	TS_SBX_OBJ },
	{ TSN_FS_LXSTAT,	TS_SBX_OBJ },
	{ TSN_FS_CHMOD,		TS_SBX_OBJ },
	{ TSN_FS_OPENAT,	TS_SBX_OBJ },
	{ TSN_FS_OPEN_MODE,	TS_SBX_OBJ },
	{ TSN_FS_OPENAT_MODE,	TS_SBX_OBJ },
	{ TSN_FS_STATAT,	TS_SBX_OBJ },
	{ TSN_FS_MKDIRAT,	TS_SBX_OBJ },
	{ TSN_FS_RMDIRAT,	TS_SBX_OBJ },
	{ TSN_FS_UNLINKAT,	TS_SBX_OBJ },
	{ TSN_FS_UTIMEAT,	TS_SBX_OBJ },
	{ TSN_FS_RENAMEAT,	TS_SBX_OBJ },
	{ TSN_FS_FSTATVFS,	TS_SBX_OBJ },
	{ TSN_FS_STATX,		TS_SBX_OBJ },
	{ TSN_FS_UTIMENS,	TS_SBX_OBJ },
	/* the system's own */
	{ TSN_FS_SYNC,		TS_SBX_SYS },
	{ TSN_FS_ATTACH_DEV,	TS_SBX_SYS },
	{ TSN_FS_DETACH_DEV,	TS_SBX_SYS },
	{ TSN_FS_MOUNTS,	TS_SBX_SYS },
	{ TSN_FS_OPN_VOL,	TS_SBX_SYS },
	{ TSN_FS_REF_DEV,	TS_SBX_SYS },
	{ TSN_TK_SET_TIM,	TS_SBX_SYS },
	{ TSN_TK_SET_TIM_U,	TS_SBX_SYS },
	{ TSN_TK_SET_UTC,	TS_SBX_SYS },
	{ TSN_DT_SETTIME,	TS_SBX_SYS },
	{ TSN_DT_SETSYSTZ,	TS_SBX_SYS },
	{ TSN_DT_SETSYSZONE,	TS_SBX_SYS },
#ifdef TSN_DT_SETRTC
	{ TSN_DT_SETRTC,	TS_SBX_SYS },
#endif
	{ TSN_TM_LOG_READ,	TS_SBX_SYS },
	{ TSN_OB_LOGIN,		TS_SBX_SYS },
	{ TSN_OB_SET_PWD,	TS_SBX_SYS },
	{ TSN_OB_ATT_VOL,	TS_SBX_SYS },
	{ TSN_OB_DET_VOL,	TS_SBX_SYS },
	{ TSN_OB_SET_DOM,	TS_SBX_SYS },
	{ TSN_OB_WIP_VOL,	TS_SBX_SYS },
	{ TSN_OB_CHK_VOL,	TS_SBX_SYS },
	{ TSN_OB_CHK_REQ,	TS_SBX_SYS },
	{ TSN_OB_CHK_BOOT,	TS_SBX_SYS },
	{ TSN_OB_CNV_VOL,	TS_SBX_SYS },
	{ TSN_OB_CNV_BOOT,	TS_SBX_SYS },
	{ TSN_OB_SEAL_RESET,	TS_SBX_SYS },
};

LOCAL CONST char * const sbx_prefix[SBX_CLASSES] = {
	"tk_", "ts_", "fs_", "dt_", "pm_", "so_", "tm_", "ob_", "dp_", "wm_", "gp_", "sr_", "us_"
};

/* The groups call fncd with these first and third arguments needs of process me, 0 for none */
LOCAL UINT sbx_group_of( UINT fncd, UBINT a0, UBINT a2, ID me )
{
	UINT	cls = TSN_CLASS(fncd), i, g;

	if ( cls < SBX_CLASSES && sbx_class[cls] != 0 ) {
		return sbx_class[cls];
	}
	for ( i = 0; i < sizeof(sbx_calls) / sizeof(sbx_calls[0]); i++ ) {
		if ( sbx_calls[i].fncd != fncd ) {
			continue;
		}
		g = sbx_calls[i].self;
		if ( ( g == SBX_SELF && (ID)a0 == me ) || ( g == SBX_SELF0 && ( (ID)a0 == me || (ID)a0 == 0 ) )
		  || ( g == SBX_SELF2 && (ID)a2 == me ) ) {
			return 0;
		}
		return sbx_calls[i].group;
	}
	return 0;
}

/*
 * A call of process me that its set shuts out (sbx, as knl_prc_sbx
 * gives it): refused (E_OACV, EX_PERM in the files), or the process
 * ended, with the console told which call it was. The gateway ends it
 * there and then (now); a layer behind it, inside a call into the
 * objects that has to come out first, has it ended as that call returns.
 */
/*
 * The person whose process it is told that it was ended by its sandbox,
 * once for the process (it does not come back), with its file's name
 */
LOCAL void sbx_note_end( ID me )
{
	UB		name[TS_FLT_FILE];
	char		text[TS_FLT_FILE + 256];
	CONST TS_UUID	*who = &knl_ob_crd_of(me)->user;

	if ( knl_ob_uuid_zero(who) || ts_uuid_cmp(who, &knl_ob_crd_system.user) == 0 ) {
		who = NULL;
	}
	if ( knl_prc_file_peek(me, name, sizeof(name)) > 0 ) {
		name[sizeof(name) - 1] = 0;
		knl_strcpy(text, "「");
		knl_strcat(text, (CONST char *)name);
		knl_strcat(text, "」が、許されていない操作をしようとしたため、終了しました。\n");
	} else {
		knl_strcpy(text, "アプリが、許されていない操作をしようとしたため、終了しました。\n");
	}
	knl_strcat(text, "保存していない内容は失われています。\n"
			 "続けて起きるときは、アプリの提供元に知らせてください。");
	knl_sys_note(SN_ERROR, "app.sandbox", who, NULL, "サンドボックスがアプリを終了しました", text);
}

LOCAL UBINT sbx_refuse( UINT fncd, UINT groups, UW sbx, ID me, BOOL now )
{
	UINT	cls = TSN_CLASS(fncd);
	CONST char *pre = ( cls < SBX_CLASSES ) ? sbx_prefix[cls] : "?";

	UINT	first = knl_prc_sbx_count(fncd, groups);

	if ( ( sbx >> TS_SBX_HOW_SHIFT ) & TS_SBX_REFUSE ) {
		if ( first != 0 ) {
			/* once per group for a process, in any build: the rest are counted (attribute sandbox_refused) */
			UB	name[TS_FLT_FILE];

			if ( knl_prc_file_peek(me, name, sizeof(name)) == 0 ) {
				name[0] = '?';		/* started from a program object: no file name */
				name[1] = 0;
			}
			DLOG(SYS, (UB *)"TessronOS: pid %d \"%s\" is refused by its sandbox (%x): %s%d (call %x, group %x);"
				  " further refusals are counted\n",
				  me, name, sbx & TS_SBX_ALL, pre, TSN_NUMBER(fncd), fncd, groups);
		}
		knl_ob_deny_note("sandbox", NULL, fncd, groups);
		return (UBINT)(BINT)( ( cls == TSN_CLASS_FS ) ? EX_PERM : E_OACV );
	}
	DLOG(SYS, (UB *)"TessronOS: pid %d breaks its sandbox (%x): %s%d (call %x, group %x), and ends\n",
		  me, sbx & TS_SBX_ALL, pre, TSN_NUMBER(fncd), fncd, groups);
	sbx_note_end(me);
	if ( now ) {
		(void)ts_ter_prc(me, TS_ABORT_SBX);	/* no return */
	}
	knl_prc_sbx_break(fncd);
	return (UBINT)(BINT)E_OACV;
}

/*
 * For the layers behind the gateway (obsvc.c): whether the caller may
 * reach what is of the groups given -- an object of a kind, opened or
 * made by its UUID -- E_OK, or as sbx_refuse answers.
 */
EXPORT ER knl_sbx_may( UINT groups, UINT fncd )
{
	UW	sbx;
	ID	me = ts_get_pid();

	if ( me <= 0 ) {
		return E_OK;
	}
	sbx = knl_prc_sbx();
	if ( ( sbx & groups & TS_SBX_ALL ) == 0 ) {
		return E_OK;
	}
	return (ER)(BINT)sbx_refuse(fncd, sbx & groups & TS_SBX_ALL, sbx, me, FALSE);
}

/*
 * An object a call of 〈機能〉 the caller took grants it (10.11.4), as the
 * window layer tells (T_OBWIN); NULL: whether it holds any such call.
 */
EXPORT BOOL knl_sbx_granted( CONST TS_UUID *uuid )
{
	CONST T_OBWIN	*win = knl_obwin();

	return (BOOL)( win != NULL && win->sbx_granted(uuid) );
}

/* What went to the console, from where the process had got to */
LOCAL INT svc_tm_log_read( UD *p_pos, UB *buf, INT max )
{
	UD	pos;
	INT	n;

	if ( max <= 0 ) {
		return 0;
	}
	if ( !knl_prc_user_ok(ts_get_pid(), p_pos, sizeof(*p_pos), TRUE)
	  || !knl_prc_user_ok(ts_get_pid(), buf, (SZ)max, TRUE) ) {
		return E_MACV;
	}
	knl_ua_get(&pos, p_pos, sizeof(pos));
	/* everything for an administrator, else the lines of the caller's own session (knl_ses_log_view) */
	n = UACCESS(tm_log_read_tag(&pos, buf, max, knl_ses_log_view(ts_get_pid())));
	knl_ua_put(p_pos, &pos, sizeof(pos));
	return n;
}

/*
 * A process's string on the console, taken in through the kernel a
 * piece at a time: each page it runs into is made sure of before it is
 * read. E_MACV when it runs into one that is not the process's, after
 * what came before it was put out.
 */
#define PUT_PIECE	256

/* What a process writes is tagged by its session, so that whose it is is known as it is read (knl_ses_log_view) */
LOCAL UW svc_tm_tag( void )
{
	return knl_ses_tag(knl_ses_of(ts_get_pid()));
}

LOCAL INT svc_tm_putstring( CONST UB *s )
{
	UB	t[PUT_PIECE];
	INT	i;
	BOOL	end = FALSE;
	UW	tag = svc_tm_tag();

	while ( !end ) {
		for ( i = 0; i < PUT_PIECE - 1; i++ ) {
			if ( ( i == 0 || ( ( (UBINT)( s + i ) ) & ( PAGE_SIZE - 1 ) ) == 0 )
			  && !user_ok(s + i, 1, FALSE) ) {
				t[i] = 0;
				(void)tm_putstring_tag(tag, t);
				return E_MACV;
			}
			t[i] = UACCESS(s[i]);
			if ( t[i] == 0 ) {
				end = TRUE;
				break;
			}
		}
		t[i] = 0;
		(void)tm_putstring_tag(tag, t);
		s += i;
	}
	return E_OK;
}

LOCAL INT svc_tm_putchar( INT c )
{
	return tm_putchar_tag(svc_tm_tag(), c);
}

LOCAL const FP tm_prc_tbl[TSN_TM_MAX + 1] = {
	[TSN_NUMBER(TSN_TM_PUTSTRING)]	= F(svc_tm_putstring),
	[TSN_NUMBER(TSN_TM_PUTCHAR)]	= F(svc_tm_putchar),
	[TSN_NUMBER(TSN_TM_LOG_READ)]	= F(svc_tm_log_read),
};

LOCAL const FP tm_svc_tbl[TSN_TM_MAX + 1] = {
	[TSN_NUMBER(TSN_TM_PUTSTRING)]	= F(tm_putstring),
	[TSN_NUMBER(TSN_TM_PUTCHAR)]	= F(tm_putchar),
	[TSN_NUMBER(TSN_TM_LOG_READ)]	= F(svc_tm_log_read),
};

/*
 * The tables of tk_ (class 0) for a task of a process (svc_tk.c), gp_
 * (class 10, the GPU), sr_ (class 11, the serial ports) and us_ (class
 * 12, USB devices of a program's own) are with what they call.
 */

/*
 * The table of rights (include/ts/svc.h, docs/design/A-svc.md, 権限の表):
 * the calls that act on the whole system and the right each takes. The
 * gateway asks before the call is made; the layers behind ask again
 * where they always did, for the kernel's own callers as well.
 */
typedef struct {
	UW	fncd;
	UB	right;		/* TSN_RIGHT_* */
} SVCRIGHT;

LOCAL const SVCRIGHT svc_rights[] = {
	{ TSN_TK_SET_TIM,	TSN_RIGHT_CLOCK },
	{ TSN_TK_SET_TIM_U,	TSN_RIGHT_CLOCK },
	{ TSN_TK_SET_UTC,	TSN_RIGHT_CLOCK },
	{ TSN_DT_SETTIME,	TSN_RIGHT_CLOCK },
	{ TSN_DT_SETSYSTZ,	TSN_RIGHT_ZONE },
	{ TSN_DT_SETSYSZONE,	TSN_RIGHT_ZONE },
#ifdef TSN_DT_SETRTC
	{ TSN_DT_SETRTC,	TSN_RIGHT_ZONE },
#endif
	{ TSN_SO_SETIFADDR,	TSN_RIGHT_ADMIN },
	{ TSN_SO_DHCP_START,	TSN_RIGHT_ADMIN },
	{ TSN_OB_ATT_VOL,	TSN_RIGHT_ADMIN },
	{ TSN_OB_DET_VOL,	TSN_RIGHT_ADMIN },
	{ TSN_OB_SET_DOM,	TSN_RIGHT_ADMIN },
	{ TSN_OB_CHK_VOL,	TSN_RIGHT_ADMIN },
	{ TSN_OB_CHK_REQ,	TSN_RIGHT_ADMIN },
	{ TSN_OB_CNV_VOL,	TSN_RIGHT_ADMIN },
	{ TSN_WM_SET_LOOK,	TSN_RIGHT_CONF_USER },
	{ TSN_KM_SET,		TSN_RIGHT_CONF_DEV },
	{ TSN_KM_SETV,		TSN_RIGHT_CONF_DEV },
};

/* Whether the credentials let ops on the object named by the string s */
EXPORT BOOL knl_svc_may_on( CONST char *role, CONST char *fixed, CONST T_OBCRD *crd, UINT ops )
{
	TS_UUID	u;

	return ( ob_fnd_sys(role, fixed, &u) >= E_OK && ( knl_ob_permit_on(&u, crd) & ops ) == ops );
}

/* E_OK when process pid has the right call fncd takes, E_OACV when not */
LOCAL ER svc_right( UINT fncd, ID pid )
{
	CONST T_OBCRD	*crd;
	BOOL		ok = FALSE;
	UINT		i, right = TSN_RIGHT_NONE;

	for ( i = 0; i < sizeof(svc_rights) / sizeof(svc_rights[0]); i++ ) {
		if ( svc_rights[i].fncd == fncd ) {
			right = svc_rights[i].right;
			break;
		}
	}
	if ( right == TSN_RIGHT_NONE ) {
		return E_OK;
	}
	crd = knl_ob_crd_of(pid);
	if ( knl_ob_is_admin(crd) ) {
		return E_OK;
	}
	switch ( right ) {
	  case TSN_RIGHT_CLOCK:
		ok = ( ( knl_ob_permit_on(&ob_uuid_clock, crd) & OB_OP_WRITE ) != 0 );
		break;
	  case TSN_RIGHT_ZONE:
		ok = knl_svc_may_on(SYSROLE_CALENDAR, SYSDEF_CALENDAR, crd, OB_OP_ATRRD | OB_OP_ATRWR);
		break;
	  case TSN_RIGHT_CONF_DEV:
		ok = knl_svc_may_on(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, crd, OB_OP_WRITE);
		break;
	  case TSN_RIGHT_CONF_USER:
		ok = knl_svc_may_on(SYSROLE_CONF_USER, SYSDEF_CONF_USER, crd, OB_OP_WRITE);
		break;
	  default:				/* TSN_RIGHT_ADMIN */
		break;
	}
	if ( !ok ) {
		knl_ob_deny_note("svc", NULL, fncd, right);
	}
	return ok ? E_OK : E_OACV;
}

/*
 * tk_cre_tsk of a task of the system process at EL0: it makes tasks of
 * protection level 2/3, as it is itself, and none that runs at EL1.
 */
LOCAL ID svc_sys_cre_tsk( CONST T_CTSK *pk )
{
	if ( pk == NULL ) {
		return E_PAR;
	}
	if ( ( pk->tskatr & TA_RNG3 ) < TA_RNG2 ) {
		return E_OACV;
	}
	return tk_cre_tsk(pk);
}

#ifdef USE_KTEST
/*
 * For the tests (TSN_TM_PAN_PROBE): a word of the process's read by the
 * kernel, with the way opened once it has made sure of it, or straight,
 * as a kernel that forgot to open it would.
 */
LOCAL UBINT svc_pan_probe( CONST UD *p, BOOL opened )
{
	if ( ts_get_pid() > 0 && !user_ok(p, sizeof(*p), FALSE) ) {
		return (UBINT)(BINT)E_MACV;
	}
	return opened ? UACCESS(*p) : *(volatile CONST UD *)p;
}
#endif

/*
 * Called from vector.S with the exception frame; returns the value for
 * the register the call's value goes back in (KNL_SVC_RET).
 *
 * A task of a process (its TCB's owner) has class 0 through
 * knl_tk_prc_tbl, where it names only its process's objects. While it
 * is in a call of any other class, which reaches the kernel's layers
 * and their locks, its svcdepth says so, and no other task of the
 * process holds it still or ends it there (svc_tk.c).
 */
EXPORT UBINT knl_svc_gateway( T_EXCFRAME *frame )
{
	UINT	fncd = (UINT)KNL_SVC_FNCD(frame);
	UINT	cls = TSN_CLASS(fncd), no = TSN_NUMBER(fncd);
	FP	fn = NULL;
	UBINT	ret;
	BOOL	inside, busy, opened;
	UW	sbx;
	TCB	*me = knl_ctxtsk;		/* interrupts are still disabled here */
	ID	prc = ( me != NULL ) ? me->owner : 0;

	/* a Linux process: its numbers are Linux's, not these classes */
	if ( prc > 0 && prc < CNF_PID_MAX && knl_lx_prc[prc] != NULL ) {
		return knl_lx_syscall(frame, prc);
	}

	if ( cls == TSN_CLASS_TK && no <= TSN_TK_MAX ) {
		fn = ( prc > 0 ) ? knl_tk_prc_tbl[no] : tk_svc_tbl[no];
	} else if ( cls == TSN_CLASS_TF && no <= TSN_TS_MAX ) {
		fn = knl_ts_svc_tbl[no];
	} else if ( cls == TSN_CLASS_DT && no <= TSN_DT_MAX ) {
		fn = ( prc > 0 ) ? knl_dt_prc_tbl[no] : knl_dt_svc_tbl[no];
	} else if ( cls == TSN_CLASS_TM && no <= TSN_TM_MAX ) {
		fn = ( prc > 0 ) ? tm_prc_tbl[no] : tm_svc_tbl[no];
	} else if ( cls == TSN_CLASS_OB && no <= TSN_OB_MAX ) {
		fn = knl_ob_svc_tbl[no];
	} else if ( cls == TSN_CLASS_FS && no <= TSN_FS_MAX ) {
		fn = knl_fs_svc_tbl[no];
	} else if ( cls == TSN_CLASS_SO && no <= TSN_SO_MAX ) {
		fn = knl_so_svc_tbl[no];
	} else if ( cls == TSN_CLASS_DP && no <= TSN_DP_MAX ) {
		fn = svc_reg_fn(&svc_dp_tbl, no);
	} else if ( cls == TSN_CLASS_WM && no <= TSN_WM_MAX ) {
		fn = svc_reg_fn(&svc_wm_tbl, no);
	} else if ( cls == TSN_CLASS_GP && no <= TSN_GP_MAX ) {
		fn = knl_gp_svc_tbl[no];
	} else if ( cls == TSN_CLASS_SR && no <= TSN_SR_MAX ) {
		fn = knl_sr_svc_tbl[no];
	} else if ( cls == TSN_CLASS_US && no <= TSN_US_MAX ) {
		fn = knl_us_svc_tbl[no];
	}
#ifdef USE_KTEST
	if ( fncd == TSN_TM_PAN_PROBE ) {
		fn = F(svc_pan_probe);
	}
#endif
	if ( fn == NULL ) {
		return (UBINT)(BINT)E_RSFN;
	}

	busy = ( prc > 0 && cls != TSN_CLASS_TK );
	if ( busy ) {
		me->svcdepth++;
	}
#ifdef USE_UITEST
	if ( prc > 0 ) {
		__atomic_fetch_add(&knl_svc_calls, 1, __ATOMIC_RELAXED);
	}
#endif
	enaint(0);				/* the system call may block or be preempted */

	/*
	 * A restricted process's call of a group it is shut out of is
	 * refused, or ends it, before anything of it is done (sbx_group_of).
	 * One that is not restricted has its set read and nothing more.
	 */
	sbx = ( prc > 0 ) ? knl_prc_sbx() : 0;
	if ( ( sbx & TS_SBX_ALL ) != 0 ) {
		UINT	g = sbx_group_of(fncd, KNL_SVC_ARG(frame, 0), KNL_SVC_ARG(frame, 2), prc) & sbx;

		/*
		 * The objects shut out, but a call of 〈機能〉 held: what it
		 * opens or makes is judged of the object itself behind the
		 * gateway (obsvc.c), where its UUID has been read
		 */
		if ( ( g & TS_SBX_OBJ ) != 0 && ( fncd == TSN_OB_OPN_OBJ || fncd == TSN_OB_CRE_OBJ )
		  && knl_sbx_granted(NULL) ) {
			g &= ~(UINT)TS_SBX_OBJ;
		}
		if ( g != 0 ) {
			ret = sbx_refuse(fncd, g, sbx, prc, TRUE);
			if ( busy ) {
				me->svcdepth--;
			}
			disint();
			return ret;
		}
	}

	/*
	 * A call that acts on the whole system is a process's to make only
	 * with the right the table of rights asks for it (svc_right). The
	 * system process's tasks are the system's, and are not asked.
	 */
	if ( prc > 0 && ( ret = (UBINT)(BINT)svc_right(fncd, prc) ) != (UBINT)E_OK ) {
		if ( busy ) {
			me->svcdepth--;
		}
		disint();
		return ret;
	}

	/*
	 * A task of the system process at EL0 is part of the system, and
	 * the kernel takes what it hands by pointer as it is: its call runs
	 * with the way to the user pages open from end to end. A process's
	 * call keeps it shut, and opens it only for what has been made sure
	 * of (UACCESS).
	 */
	opened = ( prc == 0 ) ? knl_ua_open() : FALSE;

	/*
	 * A call into the files, the sockets, the objects, drawing or the
	 * windows is not cut short by the end of its process: see
	 * knl_prc_call_enter. Drawing and the windows hold the drawing
	 * environments, the font engine, the screen's order and what the
	 * call allocated; a task taken down there would leave them half
	 * changed. So with the devices a program talks to itself -- its own
	 * USB devices, the serial ports, the calendar's clock --, whose
	 * calls hold the USB manager's lock or a driver's. A call of any
	 * class goes out through knl_prc_call_leave while the kernel has
	 * met an address of some process's that was not there, and when the
	 * process is to end: the task then does not go back to the program.
	 */
	inside = ( cls == TSN_CLASS_FS || cls == TSN_CLASS_SO || cls == TSN_CLASS_OB
		|| cls == TSN_CLASS_DP || cls == TSN_CLASS_WM || cls == TSN_CLASS_GP
		|| cls == TSN_CLASS_US || cls == TSN_CLASS_SR || cls == TSN_CLASS_DT
		|| fncd == TSN_TS_SPN_PRC || fncd == TSN_TS_SPN_OBJ
		|| fncd == TSN_TS_LKP_OBJ );
	if ( inside && knl_prc_call_enter() < E_OK ) {
		ret = (UBINT)(BINT)( ( cls == TSN_CLASS_FS ) ? EX_INTR : E_DISWAI );
	} else if ( fncd == TSN_TS_FLT_RET ) {
		/* back to where a fault's picture says: the call's own frame is turned to it */
		ret = (UBINT)(BINT)knl_prc_flt_return(frame, (CONST T_TSFLT *)KNL_SVC_ARG(frame, 0));
		if ( (BINT)ret >= E_OK ) {
			ret = KNL_SVC_RET(frame);
		}
	} else if ( fncd == TSN_TS_SIG_RET && prc > 0 ) {
		/* back from a signal's handler, its mask put back */
		ret = (UBINT)(BINT)knl_psx_sig_return(frame, (CONST T_TSSIGFR *)KNL_SVC_ARG(frame, 0));
		if ( (BINT)ret >= E_OK ) {
			ret = KNL_SVC_RET(frame);
		}
	} else {
		ret = ((SVCFN)fn)(KNL_SVC_ARG(frame, 0), KNL_SVC_ARG(frame, 1), KNL_SVC_ARG(frame, 2),
				  KNL_SVC_ARG(frame, 3), KNL_SVC_ARG(frame, 4), KNL_SVC_ARG(frame, 5),
				  KNL_SVC_ARG(frame, 6), KNL_SVC_ARG(frame, 7));
		if ( inside || knl_prc_kfaults > 0 || ( busy && knl_prc_ending() ) ) {
			knl_prc_call_leave(inside);
		}
	}
	knl_ua_close(opened);

	/* a call shut out met inside the call: the process ends now it is out */
	if ( ( sbx & TS_SBX_ALL ) != 0 && knl_prc_sbx_broke() != 0 ) {
		(void)ts_ter_prc(prc, TS_ABORT_SBX);	/* no return */
	}

	/*
	 * A signal the process catches is handed over as the call returns
	 * (include/ts/psx.h), and a process that was stopped stays here
	 * until it goes on.
	 */
	if ( prc > 0 ) {
		if ( knl_psx_deliver(frame, (UD)ret) ) {
			ret = KNL_SVC_RET(frame);	/* turned to the signal's entry */
		}
	}
	if ( busy ) {
		me->svcdepth--;
	}
	disint();
	return ret;
}
