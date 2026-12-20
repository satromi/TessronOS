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
 *	process are served by svc_tk.c, the objects by obsvc.c, the
 *	sockets by so_prc.c and the GPU by gpu_svc.c.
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
#include <ts/time.h>
#include <ts/proc.h>
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/tsfs.h>
#include "obj/obj.h"
#include "lx/lx.h"
#include <ts/dp.h>
#include <ts/wm.h>
#include <ts/fn.h>
#include <ts/mn.h>
#include <ts/tad.h>
#include <ts/tadview.h>
#include <ts/img.h>
#include <ts/kconv.h>
#include <ts/hid.h>
#include <ts/conf.h>
#include <ts/umem.h>
#include <ts/tray.h>
#include <ts/keymap.h>
#include <ts/sysdef.h>
#include <ts/psx.h>
#include <ts/sbx.h>
#include <ts/dlog.h>
#include <ts/sysnote.h>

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

/* Whether the calling process may use its memory at p..p+len for this */
LOCAL BOOL user_ok( CONST void *p, SZ len, BOOL write )
{
	return knl_prc_user_ok(ts_get_pid(), p, len, write);
}

LOCAL SZ svc_ts_get_arg( void *buf, SZ size )
{
	if ( size < 0 || ( size > 0 && !knl_prc_user_ok(ts_get_pid(), buf, size, TRUE) ) ) {
		return E_MACV;
	}
	return UACCESS(ts_get_arg(buf, size));
}

LOCAL ER svc_ts_gen_uuid( TS_UUID *p_uuid )
{
	TS_UUID	u;
	ER	er;

	if ( !user_ok(p_uuid, sizeof(*p_uuid), TRUE) ) {
		return E_MACV;
	}
	er = ts_gen_uuid(&u);
	if ( er >= E_OK ) {
		knl_ua_put(p_uuid, &u, sizeof(u));
	}
	return er;
}

/*
 * Random bytes, as programs built before the random source was an
 * object asked for them: now a read of that object (乱数), as the
 * caller, through its protection. The libraries read the object
 * themselves and no longer call this.
 */
LOCAL ER svc_ts_get_random( void *buf, SZ len )
{
	SZ	asz = 0;
	ID	key;
	ER	er;

	if ( len <= 0 ) {
		return ( len == 0 ) ? E_OK : E_PAR;
	}
	if ( !user_ok(buf, len, TRUE) ) {
		return E_MACV;
	}
	key = ob_opn_obj(&ob_uuid_random, OB_OP_READ);
	if ( key < E_OK ) {
		return (ER)key;
	}
	er = UACCESS(ob_rea_rec(key, OB_RND_DATA, 0, buf, len, &asz));
	(void)ob_cls_obj(key);
	return ( er < E_OK ) ? er : ( asz == len ) ? E_OK : E_IO;
}

/*
 * What a process does to another goes through the other's process
 * object (design 18.8, knl_obprc_may): ending it takes the right to
 * delete it, sending it a message the right to write it, looking at it
 * the right to read it. A parent may end, look at and send to its
 * children, and a child send to and look at its parent, whoever they
 * act for. Collecting a process is its parent's alone: another would
 * take its exit code from it. The system process's tasks (pid 0) are
 * not asked. Another user's process, which the caller does not see
 * (knl_obprc_sees), is not there for it (E_NOEXS) whatever it would do
 * -- look at it, wait for it, end it, signal it or send to it --, so
 * that no refusal tells it is there; only its user and an administrator
 * see it. A packet is made sure of and passes through the kernel.
 */
LOCAL ER svc_ts_ter_prc( ID pid, INT abortcd )
{
	ER	er;

	if ( ts_get_pid() > 0 && ( er = knl_obprc_may(pid, OB_OP_DELETE, OBP_PARENT) ) < E_OK ) {
		return er;
	}
	return ts_ter_prc(pid, abortcd);
}

LOCAL ER svc_ts_wai_prc( ID pid, T_PSTS *pk_psts, TMO tmout )
{
	T_PSTS	s;
	T_RPRC	r;
	ID	me = ts_get_pid();
	ER	er;

	if ( pk_psts != NULL && !user_ok(pk_psts, sizeof(*pk_psts), TRUE) ) {
		return E_MACV;
	}
	if ( me > 0 && pid != TS_PRC_ANY ) {
		if ( ts_ref_prc(pid, &r) < E_OK ) {
			return E_NOEXS;
		}
		if ( r.ppid != me ) {
			return knl_obprc_sees(pid) ? E_OACV : E_NOEXS;	/* another user's is not there */
		}
	}
	er = ts_wai_prc(pid, &s, tmout);
	if ( er >= E_OK && pk_psts != NULL ) {
		knl_ua_put(pk_psts, &s, sizeof(s));
	}
	return er;
}

LOCAL ER svc_ts_ref_prc( ID pid, T_RPRC *pk_rprc )
{
	T_RPRC	r;
	ER	er;

	if ( !user_ok(pk_rprc, sizeof(*pk_rprc), TRUE) ) {
		return E_MACV;
	}
	if ( pid != 0 && ts_get_pid() > 0
	  && ( er = knl_obprc_may(pid, OB_OP_READ, OBP_PARENT | OBP_CHILD) ) < E_OK ) {
		return er;
	}
	er = ts_ref_prc(pid, &r);
	if ( er >= E_OK ) {
		knl_ua_put(pk_rprc, &r, sizeof(r));
	}
	return er;
}

/* The message is held on the task's own stack: a task ended while it waits leaves nothing behind */
LOCAL ER svc_ts_snd_msg( ID pid, CONST T_TSMSG *msg, TMO tmout )
{
	T_TSMSG	m;
	ER	er;

	if ( !user_ok(msg, sizeof(*msg), FALSE) ) {
		return E_MACV;
	}
	if ( ts_get_pid() > 0 && ( er = knl_obprc_may(pid, OB_OP_WRITE, OBP_PARENT | OBP_CHILD) ) < E_OK ) {
		return er;
	}
	knl_ua_get(&m, msg, sizeof(m));
	return ts_snd_msg(pid, &m, tmout);
}

LOCAL ER svc_ts_rcv_msg( T_TSMSG *buf, TMO tmout )
{
	T_TSMSG	m;
	ER	er;

	if ( !user_ok(buf, sizeof(*buf), TRUE) ) {
		return E_MACV;
	}
	er = ts_rcv_msg(&m, tmout);
	if ( er >= E_OK ) {
		knl_ua_put(buf, &m, sizeof(m));
	}
	return er;
}

/* As many processors as the caller's size holds, and no more than there are */
IMPORT INT	knl_num_prc;

LOCAL INT svc_ts_ref_cpu( T_TSCPU *pk, SZ size )
{
	T_TSCPU	*c;
	SZ	want = size;
	INT	er;

	if ( size < (SZ)sizeof(T_TSCPU) ) {
		return E_PAR;
	}
	if ( !user_ok(pk, size, TRUE) ) {
		return E_MACV;
	}
	if ( want > TS_TSCPU_SIZE(knl_num_prc) ) {
		want = TS_TSCPU_SIZE(knl_num_prc);
	}
	c = (T_TSCPU *)Kmalloc((size_t)want);
	if ( c == NULL ) {
		return E_NOMEM;
	}
	er = ts_ref_cpu(c, want);
	if ( er >= E_OK ) {
		knl_ua_put(pk, c, want);
	}
	Kfree(c);
	return er;
}

LOCAL ER svc_ts_get_mono( UD *p_ns )
{
	UD	ns = 0;
	ER	er;

	if ( !user_ok(p_ns, sizeof(*p_ns), TRUE) ) {
		return E_MACV;
	}
	er = ts_get_mono(&ns);
	if ( er >= E_OK ) {
		knl_ua_put(p_ns, &ns, sizeof(ns));
	}
	return er;
}

LOCAL ER svc_ts_get_real( D *p_ns )
{
	D	ns = 0;
	ER	er;

	if ( !user_ok(p_ns, sizeof(*p_ns), TRUE) ) {
		return E_MACV;
	}
	er = ts_get_real(&ns);
	if ( er >= E_OK ) {
		knl_ua_put(p_ns, &ns, sizeof(ns));
	}
	return er;
}

/* The address wanted comes in and the one given goes out through *p_adr */
LOCAL ER svc_ts_map_mem( void **p_adr, SZ size, SZ align, UINT prot )
{
	void	*a;
	ER	er;

	if ( !user_ok(p_adr, sizeof(void *), TRUE) ) {
		return E_MACV;
	}
	knl_ua_get(&a, p_adr, sizeof(a));
	er = ts_map_mem(&a, size, align, prot);
	if ( er == E_OK ) {
		knl_ua_put(p_adr, &a, sizeof(a));
	}
	return er;
}

/* ---------------------------------------------------------------- POSIX processes (design 5.8) */

LOCAL ER user_cstr( CONST char *src, char *dst, INT max );

/*
 * What a spawn is given -- the T_SPAWN, its start-up argument and its
 * descriptors -- copied into the kernel's memory before anything is
 * looked at; spn_free lets the copies go.
 */
LOCAL ER spn_copy( CONST T_SPAWN *usp, T_SPAWN *sp )
{
	void	*arg = NULL;
	INT	*fds = NULL;

	if ( !user_ok(usp, sizeof(*sp), FALSE) ) {
		return E_MACV;
	}
	knl_ua_get(sp, usp, sizeof(*sp));
	if ( sp->argsz < 0 || sp->argsz > TS_SPN_ARG_MAX || sp->nfd < 0 || sp->nfd > TS_SPN_FD_MAX ) {
		return E_PAR;
	}
	if ( sp->argsz > 0 ) {
		if ( sp->arg == NULL || !user_ok(sp->arg, sp->argsz, FALSE) ) {
			return E_MACV;
		}
		arg = Kmalloc((size_t)sp->argsz);
		if ( arg == NULL ) {
			return E_NOMEM;
		}
		knl_ua_get(arg, sp->arg, (SZ)sp->argsz);
	}
	if ( sp->nfd > 0 ) {
		if ( sp->fds == NULL || !user_ok(sp->fds, (SZ)sp->nfd * (SZ)sizeof(INT), FALSE) ) {
			if ( arg != NULL ) Kfree(arg);
			return E_MACV;
		}
		fds = (INT *)Kmalloc(sizeof(INT) * (SZ)sp->nfd);
		if ( fds == NULL ) {
			if ( arg != NULL ) Kfree(arg);
			return E_NOMEM;
		}
		knl_ua_get(fds, sp->fds, (SZ)sp->nfd * (SZ)sizeof(INT));
	}
	sp->arg = arg;
	sp->fds = fds;
	return E_OK;
}

LOCAL void spn_free( T_SPAWN *sp )
{
	if ( sp->arg != NULL ) Kfree((void *)sp->arg);
	if ( sp->fds != NULL ) Kfree((void *)sp->fds);
}

/* A spawn by a path: the path copied too, and asked whether the caller may name it */
LOCAL ID svc_ts_spn_prc( CONST char *path, CONST T_SPAWN *usp )
{
	T_SPAWN	sp;
	char	*p;
	ID	pid;
	ER	er;

	p = (char *)Kmalloc(FS_PATH_MAX);
	if ( p == NULL ) {
		return E_NOMEM;
	}
	er = user_cstr(path, p, FS_PATH_MAX);
	if ( er >= EX_OK && !knl_fs_path_let(p, knl_ob_crd_of(ts_get_pid())) ) {
		er = EX_ACCES;
	}
	if ( er < EX_OK ) {
		Kfree(p);
		return ( er == EX_FAULT ) ? E_MACV : E_PAR;
	}
	er = spn_copy(usp, &sp);
	if ( er < E_OK ) {
		Kfree(p);
		return er;
	}
	pid = ts_spn_prc(p, &sp);
	Kfree(p);
	spn_free(&sp);
	return pid;
}

/* The object a path of the object world names */
LOCAL ER svc_ts_lkp_obj( CONST char *path, TS_UUID *p_uuid )
{
	TS_UUID	u;
	char	*p;
	ER	er;

	if ( !user_ok(p_uuid, sizeof(u), TRUE) ) {
		return E_MACV;
	}
	p = (char *)Kmalloc(FS_PATH_MAX);
	if ( p == NULL ) {
		return E_NOMEM;
	}
	er = user_cstr(path, p, FS_PATH_MAX);
	if ( er >= EX_OK && !knl_fs_path_let(p, knl_ob_crd_of(ts_get_pid())) ) {
		er = EX_ACCES;
	}
	if ( er >= EX_OK ) {
		er = knl_objfs_obj_of(p, &u);
	}
	Kfree(p);
	if ( er < EX_OK ) {
		return ( er == EX_FAULT ) ? E_MACV : ( er == EX_ACCES ) ? E_OACV
		     : ( er == EX_NOENT || er == EX_NOTDIR ) ? E_NOEXS : E_PAR;
	}
	knl_ua_put(p_uuid, &u, sizeof(u));
	return E_OK;
}

/* A spawn of the program object a link points at */
LOCAL ID svc_ts_spn_obj( CONST TS_UUID *uprog, CONST T_SPAWN *usp )
{
	T_SPAWN	sp;
	TS_UUID	prog;
	ID	pid;
	ER	er;

	if ( !user_ok(uprog, sizeof(prog), FALSE) ) {
		return E_MACV;
	}
	knl_ua_get(&prog, uprog, sizeof(prog));
	er = spn_copy(usp, &sp);
	if ( er < E_OK ) {
		return er;
	}
	pid = ts_spn_obj(&prog, &sp);
	spn_free(&sp);
	return pid;
}

LOCAL INT svc_ts_get_inh( INT *fds, INT max )
{
	INT	*k, n;

	if ( max < 0 || max > TS_SPN_FD_MAX ) {
		return E_PAR;
	}
	if ( max == 0 ) {
		return ts_get_inh(NULL, 0);
	}
	if ( !user_ok(fds, (SZ)max * (SZ)sizeof(INT), TRUE) ) {
		return E_MACV;
	}
	k = (INT *)Kmalloc(sizeof(INT) * (SZ)max);
	if ( k == NULL ) {
		return E_NOMEM;
	}
	n = ts_get_inh(k, max);
	if ( n > 0 ) {
		knl_ua_put(fds, k, (SZ)( ( n < max ) ? n : max ) * (SZ)sizeof(INT));
	}
	Kfree(k);
	return n;
}

LOCAL ID svc_ts_wai_psx( ID pid, UINT options, INT *p_status )
{
	INT	st = 0;
	ID	r;

	if ( p_status != NULL && !user_ok(p_status, sizeof(INT), TRUE) ) {
		return E_MACV;
	}
	r = ts_wai_psx(pid, options, &st);
	if ( r > 0 && p_status != NULL ) {
		knl_ua_put(p_status, &st, sizeof(st));
	}
	return r;
}

LOCAL ER svc_ts_sig_set( UINT what, CONST T_TSSIG *in, T_TSSIG *old )
{
	T_TSSIG	i, o;
	ER	er;

	if ( ( in != NULL && !user_ok(in, sizeof(i), FALSE) )
	  || ( old != NULL && !user_ok(old, sizeof(o), TRUE) ) ) {
		return E_MACV;
	}
	if ( in != NULL ) knl_ua_get(&i, in, sizeof(i));
	er = ts_sig_set(what, ( in != NULL ) ? &i : NULL, ( old != NULL ) ? &o : NULL);
	if ( er >= E_OK && old != NULL ) {
		knl_ua_put(old, &o, sizeof(o));
	}
	return er;
}

LOCAL ER svc_ts_slp_psx( UD ns, UD *p_left )
{
	UD	left = 0;
	ER	er;

	if ( p_left != NULL && !user_ok(p_left, sizeof(UD), TRUE) ) {
		return E_MACV;
	}
	er = ts_slp_psx(ns, &left);
	if ( p_left != NULL ) {
		knl_ua_put(p_left, &left, sizeof(left));
	}
	return er;
}

LOCAL ER svc_ts_ref_psx( ID pid, T_PSXREF *pk )
{
	T_PSXREF r;
	ER	er;

	if ( !user_ok(pk, sizeof(r), TRUE) ) {
		return E_MACV;
	}
	er = ts_ref_psx(pid, &r);
	if ( er >= E_OK ) {
		knl_ua_put(pk, &r, sizeof(r));
	}
	return er;
}

#define LST_PRC_MAX	4096

LOCAL INT svc_ts_lst_prc( ID *pids, INT max )
{
	ID	*k;
	INT	n;

	if ( max <= 0 ) return 0;
	if ( max > LST_PRC_MAX ) max = LST_PRC_MAX;
	if ( !user_ok(pids, sizeof(ID) * (SZ)max, TRUE) ) {
		return E_MACV;
	}
	k = (ID *)Kmalloc(sizeof(ID) * (SZ)max);
	if ( k == NULL ) return E_NOMEM;
	n = ts_lst_prc(k, max);
	if ( n > 0 ) {
		knl_ua_put(pids, k, sizeof(ID) * (SZ)n);
	}
	Kfree(k);
	return n;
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
 * An object a call of 〈機能〉 the caller took grants it (10.11.4): its
 * window, that window's content and queue of requests, the window of a
 * call still waiting for the caller to take it, and the caller's own
 * windows made under a window lent it (ob_cre_obj with "sub"), which it
 * opens to draw in. NULL: whether it holds any such call.
 */
EXPORT BOOL knl_sbx_granted( CONST TS_UUID *uuid )
{
	T_WMWIN	w;
	TS_UUID	pu;
	INT	wid;

	if ( knl_wmfunc_granted(uuid, WM_FN_GRANT_ALL | WM_FN_GRANT_TAKE) ) {
		return TRUE;
	}
	if ( uuid == NULL || ( wid = wm_obj_wid(uuid) ) <= 0 || wm_obj_maker(wid) != ts_get_pid()
	  || wm_ref(wid, &w) < E_OK || w.parent <= 0 || wm_obj_uuid(w.parent, &pu) < E_OK ) {
		return FALSE;
	}
	return knl_wmfunc_granted(&pu, WM_FN_GRANT_SUB);
}

LOCAL ER svc_ts_set_sbx( UINT groups, UINT how )
{
	return knl_prc_set_sbx(groups, how);
}

LOCAL INT svc_ts_get_sbx( void )
{
	return (INT)knl_prc_sbx();
}

#ifdef TSN_TS_SET_TLS
IMPORT ER knl_set_tls( UBINT tp );	/* the calling task's thread pointer (kernel/sysdepend/cpu) */
#endif

LOCAL const FP ts_svc_tbl[TSN_TS_MAX + 1] = {
	[TSN_NUMBER(TSN_TS_SPN_PRC)]	= F(svc_ts_spn_prc),
	[TSN_NUMBER(TSN_TS_GET_INH)]	= F(svc_ts_get_inh),
	[TSN_NUMBER(TSN_TS_WAI_PSX)]	= F(svc_ts_wai_psx),
	[TSN_NUMBER(TSN_TS_KIL_PRC)]	= F(ts_kil_prc),
	[TSN_NUMBER(TSN_TS_SIG_SET)]	= F(svc_ts_sig_set),
	[TSN_NUMBER(TSN_TS_SIG_RET)]	= F(ts_sig_ret),	/* taken by the gateway itself */
	[TSN_NUMBER(TSN_TS_SIG_SUS)]	= F(ts_sig_sus),
	[TSN_NUMBER(TSN_TS_SLP_PSX)]	= F(svc_ts_slp_psx),
	[TSN_NUMBER(TSN_TS_SIG_ALM)]	= F(ts_sig_alm),
	[TSN_NUMBER(TSN_TS_SET_PGID)]	= F(ts_set_pgid),
	[TSN_NUMBER(TSN_TS_GET_PGID)]	= F(ts_get_pgid),
	[TSN_NUMBER(TSN_TS_SET_SID)]	= F(ts_set_sid),
	[TSN_NUMBER(TSN_TS_GET_SID)]	= F(ts_get_sid),
	[TSN_NUMBER(TSN_TS_GET_PPID)]	= F(ts_get_ppid),
	[TSN_NUMBER(TSN_TS_REF_PSX)]	= F(svc_ts_ref_psx),
	[TSN_NUMBER(TSN_TS_LST_PRC)]	= F(svc_ts_lst_prc),
	[TSN_NUMBER(TSN_TS_SPN_OBJ)]	= F(svc_ts_spn_obj),
	[TSN_NUMBER(TSN_TS_LKP_OBJ)]	= F(svc_ts_lkp_obj),
	[TSN_NUMBER(TSN_TS_GET_MONO)]	= F(svc_ts_get_mono),
	[TSN_NUMBER(TSN_TS_GET_REAL)]	= F(svc_ts_get_real),
	[TSN_NUMBER(TSN_TS_REF_CPU)]	= F(svc_ts_ref_cpu),
	[TSN_NUMBER(TSN_TS_DEF_FLT)]	= F(ts_def_flt),
	[TSN_NUMBER(TSN_TS_FLT_RET)]	= F(ts_flt_ret),	/* taken by the gateway itself */
	[TSN_NUMBER(TSN_TS_EXT_PRC)]	= F(ts_ext_prc),
	[TSN_NUMBER(TSN_TS_TER_PRC)]	= F(svc_ts_ter_prc),
	[TSN_NUMBER(TSN_TS_WAI_PRC)]	= F(svc_ts_wai_prc),
	[TSN_NUMBER(TSN_TS_REF_PRC)]	= F(svc_ts_ref_prc),
	[TSN_NUMBER(TSN_TS_GET_PID)]	= F(ts_get_pid),
	[TSN_NUMBER(TSN_TS_GEN_UUID)]	= F(svc_ts_gen_uuid),
	[TSN_NUMBER(TSN_TS_GET_RANDOM)]	= F(svc_ts_get_random),
	[TSN_NUMBER(TSN_TS_SND_MSG)]	= F(svc_ts_snd_msg),
	[TSN_NUMBER(TSN_TS_RCV_MSG)]	= F(svc_ts_rcv_msg),
	[TSN_NUMBER(TSN_TS_GET_ARG)]	= F(svc_ts_get_arg),
	[TSN_NUMBER(TSN_TS_MAP_MEM)]	= F(svc_ts_map_mem),
	[TSN_NUMBER(TSN_TS_UNM_MEM)]	= F(ts_unm_mem),
	[TSN_NUMBER(TSN_TS_CTL_MEM)]	= F(ts_ctl_mem),
	[TSN_NUMBER(TSN_TS_SET_SBX)]	= F(svc_ts_set_sbx),
	[TSN_NUMBER(TSN_TS_GET_SBX)]	= F(svc_ts_get_sbx),
#ifdef TSN_TS_SET_TLS
	[TSN_NUMBER(TSN_TS_SET_TLS)]	= F(knl_set_tls),
#endif
};

/*
 * dt_ from a process: what it hands by pointer is made sure of and
 * copied through the kernel's own, as for the other classes. The
 * system process's tasks (pid 0) call the calendar as it is.
 */
LOCAL ER svc_dt_gettime( TS_TIME *p_t )
{
	TS_TIME	t = 0;
	ER	er;

	if ( !user_ok(p_t, sizeof(*p_t), TRUE) ) {
		return E_MACV;
	}
	er = dt_gettime(&t);
	if ( er >= E_OK ) {
		knl_ua_put(p_t, &t, sizeof(t));
	}
	return er;
}

/* A time turned into its fields, in UTC or in the system's zone */
LOCAL ER dt_fields( CONST TS_TIME *t, TS_TM *tm, BOOL local )
{
	TS_TIME	v;
	TS_TM	f;
	ER	er;

	if ( !user_ok(t, sizeof(*t), FALSE) || !user_ok(tm, sizeof(*tm), TRUE) ) {
		return E_MACV;
	}
	knl_ua_get(&v, t, sizeof(v));
	er = local ? dt_localtime(&v, &f) : dt_gmtime(&v, &f);
	if ( er >= E_OK ) {
		knl_ua_put(tm, &f, sizeof(f));
	}
	return er;
}

LOCAL ER svc_dt_gmtime( CONST TS_TIME *t, TS_TM *tm )
{
	return dt_fields(t, tm, FALSE);
}

LOCAL ER svc_dt_localtime( CONST TS_TIME *t, TS_TM *tm )
{
	return dt_fields(t, tm, TRUE);
}

LOCAL ER svc_dt_mktime( CONST TS_TM *tm, TS_TIME *p_t )
{
	TS_TM	f;
	TS_TIME	t = 0;
	ER	er;

	if ( !user_ok(tm, sizeof(*tm), FALSE) || !user_ok(p_t, sizeof(*p_t), TRUE) ) {
		return E_MACV;
	}
	knl_ua_get(&f, tm, sizeof(f));
	er = dt_mktime(&f, &t);
	if ( er >= E_OK ) {
		knl_ua_put(p_t, &t, sizeof(t));
	}
	return er;
}

LOCAL ER svc_dt_getsystz( INT *p_minutes )
{
	INT	z = 0;
	ER	er;

	if ( !user_ok(p_minutes, sizeof(*p_minutes), TRUE) ) {
		return E_MACV;
	}
	er = dt_getsystz(&z);
	if ( er >= E_OK ) {
		knl_ua_put(p_minutes, &z, sizeof(z));
	}
	return er;
}

LOCAL INT svc_dt_getsyszone( char *name, INT max )
{
	char	z[DT_ZONE_MAX];
	INT	n;

	if ( max <= 0 || !user_ok(name, (SZ)max, TRUE) ) {
		return E_MACV;
	}
	n = dt_getsyszone(z, sizeof(z));
	if ( n >= 0 ) {
		if ( n >= max ) return E_PAR;
		knl_ua_put(name, z, n + 1);
	}
	return n;
}

LOCAL ER svc_dt_setsyszone( CONST char *name, INT minutes )
{
	char	z[DT_ZONE_MAX];
	INT	i;

	for ( i = 0; i < DT_ZONE_MAX; i++ ) {
		if ( !user_ok(name + i, 1, FALSE) ) return E_MACV;
		knl_ua_get(&z[i], name + i, 1);
		if ( z[i] == '\0' ) return dt_setsyszone(z, minutes);
	}
	return E_PAR;
}

#ifdef TSN_DT_GETRTC
LOCAL ER svc_dt_getrtc( INT *p_mode )
{
	INT	m = 0;
	ER	er;

	if ( !user_ok(p_mode, sizeof(*p_mode), TRUE) ) {
		return E_MACV;
	}
	er = dt_getrtc(&m);
	if ( er >= E_OK ) {
		knl_ua_put(p_mode, &m, sizeof(m));
	}
	return er;
}
#endif

LOCAL const FP dt_prc_tbl[TSN_DT_MAX + 1] = {
	[TSN_NUMBER(TSN_DT_GETTIME)]	= F(svc_dt_gettime),
	[TSN_NUMBER(TSN_DT_SETTIME)]	= F(dt_settime),
	[TSN_NUMBER(TSN_DT_GMTIME)]	= F(svc_dt_gmtime),
	[TSN_NUMBER(TSN_DT_LOCALTIME)]	= F(svc_dt_localtime),
	[TSN_NUMBER(TSN_DT_MKTIME)]	= F(svc_dt_mktime),
	[TSN_NUMBER(TSN_DT_GETSYSTZ)]	= F(svc_dt_getsystz),
	[TSN_NUMBER(TSN_DT_SETSYSTZ)]	= F(dt_setsystz),
	[TSN_NUMBER(TSN_DT_GETSYSZONE)]	= F(svc_dt_getsyszone),
	[TSN_NUMBER(TSN_DT_SETSYSZONE)]	= F(svc_dt_setsyszone),
#ifdef TSN_DT_GETRTC
	[TSN_NUMBER(TSN_DT_GETRTC)]	= F(svc_dt_getrtc),
	[TSN_NUMBER(TSN_DT_SETRTC)]	= F(dt_setrtc),
#endif
};

LOCAL const FP dt_svc_tbl[TSN_DT_MAX + 1] = {
	[TSN_NUMBER(TSN_DT_GETTIME)]	= F(dt_gettime),
	[TSN_NUMBER(TSN_DT_SETTIME)]	= F(dt_settime),
	[TSN_NUMBER(TSN_DT_GMTIME)]	= F(dt_gmtime),
	[TSN_NUMBER(TSN_DT_LOCALTIME)]	= F(dt_localtime),
	[TSN_NUMBER(TSN_DT_MKTIME)]	= F(dt_mktime),
	[TSN_NUMBER(TSN_DT_GETSYSTZ)]	= F(dt_getsystz),
	[TSN_NUMBER(TSN_DT_SETSYSTZ)]	= F(dt_setsystz),
	[TSN_NUMBER(TSN_DT_GETSYSZONE)]	= F(dt_getsyszone),
	[TSN_NUMBER(TSN_DT_SETSYSZONE)]	= F(dt_setsyszone),
#ifdef TSN_DT_GETRTC
	[TSN_NUMBER(TSN_DT_GETRTC)]	= F(dt_getrtc),
	[TSN_NUMBER(TSN_DT_SETRTC)]	= F(dt_setrtc),
#endif
};

/* ob_ (class 7): peripheral_kernel/obj/obsvc.c, which makes sure of every pointer */
IMPORT const FP knl_ob_svc_tbl[TSN_OB_MAX + 1];

/*
 * fs_ from a process. A path is taken only in its plain form -- no "."
 * or ".." and no empty part -- so that what it names is what it says,
 * and the files an object store keeps its objects in are closed to all
 * but administrators: a process reaches objects through ob_, where
 * their protection is (design 18.9). A disk's volume, whose files have
 * no owner, is reached as a whole (knl_fs_mount_kind, design 7.2):
 * one the system mounted for itself (/boot, /tslog: the kernel, the
 * loader, the start-up settings) by the administrators alone, for
 * reading too, and a medium under FS_MEDIA_DIR by who mounted it and
 * the administrators. An administrator for a while (ob_end_adm) is one
 * while the rights hold, as knl_ob_crd_of says. The kernel's own use of
 * fs_ -- the system's update, the packages, the store -- does not come
 * this way.
 */
EXPORT BOOL knl_fs_path_let( CONST char *path, CONST T_OBCRD *crd )
{
	TS_UUID	owner;
	INT	i, part = 0;

	if ( path == NULL || path[0] != '/' ) {
		return ( path != NULL );	/* the file layer answers for these */
	}
	for ( i = 1; ; i++ ) {
		if ( path[i] == '/' || path[i] == 0 ) {
			CONST char *p = path + i - part;

			if ( part == 0 && path[i] == '/' ) return FALSE;		/* "//" */
			if ( part == 1 && p[0] == '.' ) return FALSE;
			if ( part == 2 && p[0] == '.' && p[1] == '.' ) return FALSE;
			if ( path[i] == 0 ) break;
			part = 0;
		} else {
			part++;
		}
	}
	if ( crd == NULL ) {
		return FALSE;
	}
	if ( knl_ob_is_admin(crd) ) {
		return TRUE;
	}
	switch ( knl_fs_mount_kind(path, &owner) ) {
	  case FS_MT_SYSTEM:
		return FALSE;
	  case FS_MT_MEDIA:
		if ( knl_ob_uuid_zero(&owner) || ts_uuid_cmp(&owner, &crd->user) != 0 ) {
			return FALSE;
		}
		break;
	  default:
		break;
	}
	return !knl_tsfs_guards(path);
}

/*
 * A string of the process's taken into dst (max bytes, the terminator
 * included): EX_FAULT when it is not the process's to read, and
 * EX_NAMETOOLONG when it does not end in time -- a path cut short
 * would name something else.
 */
LOCAL ER user_cstr( CONST char *src, char *dst, INT max )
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

/* A path of the process's, taken in and let through knl_fs_path_let */
LOCAL ER user_path( CONST char *src, char *dst )
{
	ER	er = user_cstr(src, dst, FS_PATH_MAX);

	if ( er < EX_OK ) {
		return er;
	}
	return knl_fs_path_let(dst, knl_ob_crd_of(ts_get_pid())) ? EX_OK : EX_ACCES;
}

/* A descriptor the calling process opened itself */
LOCAL BOOL fd_mine( INT fd )
{
	ID	pid = ts_get_pid();

	return ( pid > 0 && knl_fs_mine(fd, pid) );
}

LOCAL INT svc_fs_open( CONST char *path, UINT oflags )
{
	char	p[FS_PATH_MAX];
	ID	pid = ts_get_pid();
	ER	er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( pid <= 0 ) return EX_PERM;		/* not a process: nobody would own it */
	return knl_fs_open_as(p, oflags, pid);
}

LOCAL INT svc_fs_open_mode( CONST char *path, UINT oflags, UINT mode )
{
	char	p[FS_PATH_MAX];
	ID	pid = ts_get_pid();
	ER	er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( pid <= 0 ) return EX_PERM;
	return knl_fs_open_mode_as(p, oflags, mode & 07777, pid);
}

LOCAL ER svc_fs_close( INT fd )
{
	return fd_mine(fd) ? fs_close(fd) : EX_BADF;
}

/*
 * A process's read or write goes to the file layer in pieces of up to
 * FS_PRC_PIECE. Between them it looks whether the process is to end
 * (ts_ter_prc while it is inside, knl_prc_call_enter), and if so stops
 * with what it has moved: a process ended in the middle of a large
 * transfer is out of the file layer after one piece, and the volume is
 * as a short read or write leaves it.
 */
#define FS_PRC_PIECE	( 256 * 1024 )

/*
 * off < 0: at the descriptor's offset, its lock held across the pieces
 * so that another thread's read or write of it comes before or after
 * the whole; else at off, the descriptor's offset not touched.
 */
LOCAL INT fs_pieces( INT fd, UB *buf, SZ len, BOOL wr, D off )
{
	T_FILE	*hold = ( off < 0 ) ? knl_fs_pos_hold(fd) : NULL;
	SZ	done = 0, want;
	INT	n;

	do {
		want = ( len - done > FS_PRC_PIECE ) ? FS_PRC_PIECE : len - done;
		if ( off < 0 ) {
			n = UACCESS(wr ? fs_write(fd, buf + done, want) : fs_read(fd, buf + done, want));
		} else {
			n = UACCESS(wr ? fs_pwrite(fd, buf + done, want, off + done) : fs_pread(fd, buf + done, want, off + done));
		}
		if ( n <= 0 ) {
			if ( done == 0 ) done = n;
			break;
		}
		done += n;
	} while ( n == (INT)want && done < len && !knl_prc_ending() );

	knl_fs_pos_free(hold);
	return (INT)done;
}

LOCAL INT svc_fs_read( INT fd, void *buf, SZ len )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( len < 0 ) return EX_INVAL;
	if ( len > 0 && !user_ok(buf, len, TRUE) ) return EX_FAULT;
	return fs_pieces(fd, (UB *)buf, len, FALSE, -1);
}

LOCAL INT svc_fs_write( INT fd, CONST void *buf, SZ len )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( len < 0 ) return EX_INVAL;
	if ( len > 0 && !user_ok(buf, len, FALSE) ) return EX_FAULT;
	return fs_pieces(fd, (UB *)buf, len, TRUE, -1);
}

/* pread and pwrite: at off, the descriptor's offset not touched */
LOCAL INT svc_fs_pread( INT fd, void *buf, SZ len, D off )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( len < 0 || off < 0 ) return EX_INVAL;
	if ( len > 0 && !user_ok(buf, len, TRUE) ) return EX_FAULT;
	if ( len == 0 ) return fs_pread(fd, buf, 0, off);	/* what may not be read at an offset still told */
	return fs_pieces(fd, (UB *)buf, len, FALSE, off);
}

LOCAL INT svc_fs_pwrite( INT fd, CONST void *buf, SZ len, D off )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( len < 0 || off < 0 ) return EX_INVAL;
	if ( len > 0 && !user_ok(buf, len, FALSE) ) return EX_FAULT;
	if ( len == 0 ) return fs_pwrite(fd, buf, 0, off);
	return fs_pieces(fd, (UB *)buf, len, TRUE, off);
}

/*
 * readv and writev: the vector as one transfer at the descriptor's
 * offset, its lock held across the whole, so that another thread's read
 * or write of the open file comes before or after it (a pipe or a
 * terminal has no lock). The vector is taken into the kernel and each
 * piece looked at first; each goes in pieces of FS_PRC_PIECE as a read
 * or write does, and a short one ends it.
 */
#define FS_IOV_MAX	1024

LOCAL INT svc_fs_rwv( INT fd, CONST T_FSIOV *uiov, INT cnt, BOOL wr )
{
	T_FSIOV	*v;
	T_FILE	*hold;
	SZ	total = 0;
	INT	i, n = 0;

	if ( !fd_mine(fd) ) return EX_BADF;
	if ( cnt < 0 || cnt > FS_IOV_MAX ) return EX_INVAL;
	if ( cnt == 0 ) return 0;
	if ( !user_ok(uiov, (SZ)cnt * (SZ)sizeof(T_FSIOV), FALSE) ) return EX_FAULT;
	v = (T_FSIOV *)Kmalloc((SZ)cnt * (SZ)sizeof(T_FSIOV));
	if ( v == NULL ) return EX_NOMEM;
	knl_ua_get(v, uiov, (SZ)cnt * (SZ)sizeof(T_FSIOV));
	for ( i = 0; i < cnt; i++ ) {
		if ( v[i].len < 0 || v[i].len > (SZ)0x7FFFF000 - total ) {
			Kfree(v);
			return EX_INVAL;
		}
		if ( v[i].len > 0 && !user_ok(v[i].base, v[i].len, !wr) ) {
			Kfree(v);
			return EX_FAULT;
		}
		total += v[i].len;
	}
	hold = knl_fs_pos_hold(fd);
	total = 0;
	for ( i = 0; i < cnt; i++ ) {
		if ( v[i].len == 0 ) continue;
		n = fs_pieces(fd, (UB *)v[i].base, v[i].len, wr, -1);
		if ( n < 0 ) break;
		total += n;
		if ( n < v[i].len || knl_prc_ending() ) break;
	}
	knl_fs_pos_free(hold);
	Kfree(v);
	return ( total > 0 || n >= 0 ) ? (INT)total : n;
}

LOCAL INT svc_fs_readv( INT fd, CONST T_FSIOV *iov, INT cnt )	{ return svc_fs_rwv(fd, iov, cnt, FALSE); }
LOCAL INT svc_fs_writev( INT fd, CONST T_FSIOV *iov, INT cnt )	{ return svc_fs_rwv(fd, iov, cnt, TRUE); }

LOCAL D svc_fs_lseek( INT fd, D offset, INT whence )
{
	return fd_mine(fd) ? fs_lseek(fd, offset, whence) : EX_BADF;
}

LOCAL ER svc_fs_stat( CONST char *path, T_FSTAT *st )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	return UACCESS(fs_stat(p, st));
}

LOCAL ER svc_fs_fstat( INT fd, T_FSTAT *st )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	return UACCESS(fs_fstat(fd, st));
}

LOCAL ER svc_fs_ftruncate( INT fd, UD len )
{
	return fd_mine(fd) ? fs_ftruncate(fd, len) : EX_BADF;
}

LOCAL ER svc_fs_truncate( CONST char *path, UD len )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_truncate(p, len);
}

#define GETDENTS_MAX	1024

LOCAL INT svc_fs_getdents( INT fd, T_DIRENT *buf, INT nent )
{
	if ( !fd_mine(fd) ) return EX_BADF;
	if ( nent <= 0 || nent > GETDENTS_MAX ) return EX_INVAL;
	if ( !user_ok(buf, (SZ)nent * (SZ)sizeof(T_DIRENT), TRUE) ) return EX_FAULT;
	return UACCESS(fs_getdents(fd, buf, nent));
}

LOCAL ER svc_fs_mkdir( CONST char *path )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_mkdir(p);
}

LOCAL ER svc_fs_rmdir( CONST char *path )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_rmdir(p);
}

LOCAL ER svc_fs_unlink( CONST char *path )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_unlink(p);
}

LOCAL ER svc_fs_rename( CONST char *from, CONST char *to )
{
	char	f[FS_PATH_MAX], t[FS_PATH_MAX];
	ER	er = user_path(from, f);

	if ( er < EX_OK ) return er;
	er = user_path(to, t);
	return ( er < EX_OK ) ? er : fs_rename(f, t);
}

LOCAL ER svc_fs_statvfs( CONST char *path, T_FSSTAT *st )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	return UACCESS(fs_statvfs(p, st));
}

/*
 * Mounting through a device object's key (design 12.2.3): the key and
 * its rights say everything, so nothing more is looked at here than
 * the fimp's name, copied in. No name: the kind on the disk says.
 */
LOCAL ER svc_fs_attach_dev( ID devkey, CONST char *fimpnm, UINT flags )
{
	char	f[FS_FIMPNM_MAX];
	ER	er;

	if ( fimpnm == NULL ) return fs_attach_dev(devkey, NULL, flags);
	if ( ( er = user_cstr(fimpnm, f, sizeof(f)) ) < EX_OK ) return er;
	return fs_attach_dev(devkey, f, flags);
}

LOCAL ER svc_fs_utime( CONST char *path, UD mtime )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_utime(p, mtime);
}

LOCAL INT svc_fs_mounts( T_FSMNT *buf, INT max )
{
	if ( max < 0 || max > FS_MAX_MOUNT * 4 ) return EX_INVAL;
	if ( max > 0 && !user_ok(buf, (SZ)max * (SZ)sizeof(T_FSMNT), TRUE) ) return EX_FAULT;
	return UACCESS(fs_mounts(buf, max));
}

/* ---------------------------------------------------------------- the POSIX layer's (design 5.8) */

LOCAL INT svc_fs_dup( INT fd )
{
	return fd_mine(fd) ? knl_fs_dup_as(fd, ts_get_pid()) : EX_BADF;
}

LOCAL ER svc_fs_pipe( INT *ufd )
{
	INT	fd[2];
	ER	er;

	if ( !user_ok(ufd, sizeof(fd), TRUE) ) return EX_FAULT;
	er = knl_fs_pipe_as(fd, ts_get_pid());
	if ( er >= EX_OK ) {
		knl_ua_put(ufd, fd, sizeof(fd));
	}
	return er;
}

LOCAL ER svc_fs_xstat( CONST char *path, T_FSXSTAT *st )
{
	char		p[FS_PATH_MAX];
	T_FSXSTAT	x;
	ER		er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	er = fs_xstat(p, &x);
	if ( er >= EX_OK ) knl_ua_put(st, &x, sizeof(x));
	return er;
}

/*
 * The times to the nanosecond: a path from the top of the tree (vd
 * FS_AT_TREE, let through as fs_xstat's) or below a disk's root opened
 * by fs_opn_vol; as much of T_FSSTATX as the caller's size
 */
LOCAL ER at_path_in( INT vd, CONST char *path, char *p )
{
	if ( vd == FS_AT_TREE ) return user_path(path, p);
	if ( !fd_mine(vd) ) return EX_BADF;
	return user_cstr(path, p, FS_PATH_MAX);
}

LOCAL ER svc_fs_statx( INT vd, CONST char *path, UINT flags, T_FSSTATX *st, SZ size )
{
	char		p[FS_PATH_MAX];
	T_FSSTATX	x;
	ER		er;

	if ( size <= 0 ) return EX_INVAL;
	if ( size > (SZ)sizeof(x) ) size = (SZ)sizeof(x);
	if ( ( er = at_path_in(vd, path, p) ) < EX_OK ) return er;
	if ( !user_ok(st, size, TRUE) ) return EX_FAULT;
	er = fs_statx(vd, p, flags, &x, (SZ)sizeof(x));
	if ( er >= EX_OK ) knl_ua_put(st, &x, size);
	return er;
}

LOCAL ER svc_fs_fstatx( INT fd, T_FSSTATX *st, SZ size )
{
	T_FSSTATX	x;
	ER		er;

	if ( !fd_mine(fd) ) return EX_BADF;
	if ( size <= 0 ) return EX_INVAL;
	if ( size > (SZ)sizeof(x) ) size = (SZ)sizeof(x);
	if ( !user_ok(st, size, TRUE) ) return EX_FAULT;
	er = fs_fstatx(fd, &x, (SZ)sizeof(x));
	if ( er >= EX_OK ) knl_ua_put(st, &x, size);
	return er;
}

LOCAL ER svc_fs_utimens( INT vd, CONST char *path, CONST T_FSTIME *t, UINT flags )
{
	char		p[FS_PATH_MAX];
	T_FSTIME	k[2];
	ER		er;

	if ( ( er = at_path_in(vd, path, p) ) < EX_OK ) return er;
	if ( t != NULL ) {
		if ( !user_ok(t, sizeof(k), FALSE) ) return EX_FAULT;
		knl_ua_get(k, t, sizeof(k));
	}
	return fs_utimens(vd, p, ( t != NULL ) ? k : NULL, flags);
}

LOCAL ER svc_fs_futimens( INT fd, CONST T_FSTIME *t )
{
	T_FSTIME	k[2];

	if ( !fd_mine(fd) ) return EX_BADF;
	if ( t != NULL ) {
		if ( !user_ok(t, sizeof(k), FALSE) ) return EX_FAULT;
		knl_ua_get(k, t, sizeof(k));
	}
	return fs_futimens(fd, ( t != NULL ) ? k : NULL);
}

LOCAL ER svc_fs_fxstat( INT fd, T_FSXSTAT *st )
{
	T_FSXSTAT	x;
	ER		er;

	if ( !fd_mine(fd) ) return EX_BADF;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	er = fs_fxstat(fd, &x);
	if ( er >= EX_OK ) knl_ua_put(st, &x, sizeof(x));
	return er;
}

/* What a request takes in and gives out through its argument */
LOCAL INT ioc_size( UINT cmd, BOOL *p_in, BOOL *p_out )
{
	*p_in = *p_out = FALSE;
	switch ( cmd ) {
	  case FS_IOC_TCGETS:	*p_out = TRUE; return sizeof(T_FSTERMIOS);
	  case FS_IOC_TCSETS:
	  case FS_IOC_TCSETSW:
	  case FS_IOC_TCSETSF:	*p_in = TRUE; return sizeof(T_FSTERMIOS);
	  case FS_IOC_GWINSZ:	*p_out = TRUE; return sizeof(T_FSWINSZ);
	  case FS_IOC_SWINSZ:	*p_in = TRUE; return sizeof(T_FSWINSZ);
	  case FS_IOC_GPGRP:
	  case FS_IOC_GPTN:
	  case FS_IOC_NREAD:
	  case FS_IOC_GSID:	*p_out = TRUE; return sizeof(INT);
	  case FS_IOC_SPGRP:
	  case FS_IOC_FLUSH:	*p_in = TRUE; return sizeof(INT);
	  case FS_IOC_SCTTY:
	  case FS_IOC_NOTTY:
	  case FS_IOC_DRAIN:
	  case FS_IOC_ISTTY:	return 0;
	  default:		return -1;
	}
}

LOCAL ER svc_fs_ioctl( INT fd, UINT cmd, void *arg )
{
	UB	k[sizeof(T_FSTERMIOS) + sizeof(T_FSWINSZ) + 16];
	BOOL	in, out;
	INT	n;
	ER	er;

	if ( !fd_mine(fd) ) return EX_BADF;
	n = ioc_size(cmd, &in, &out);
	if ( n < 0 ) return EX_NOTTY;
	if ( n > 0 && !user_ok(arg, n, out) ) return EX_FAULT;
	knl_memset(k, 0, sizeof(k));
	if ( in ) knl_ua_get(k, arg, n);
	er = fs_ioctl(fd, cmd, k);
	if ( er >= EX_OK && out ) knl_ua_put(arg, k, n);
	return er;
}

LOCAL INT svc_fs_fcntl( INT fd, INT cmd, INT arg )
{
	return fd_mine(fd) ? fs_fcntl(fd, cmd, arg) : EX_BADF;
}

#define POLL_MAX	256

LOCAL INT svc_fs_poll( T_FSPOLL *ufds, INT n, TMO tmout )
{
	T_FSPOLL	*k;
	BOOL		*bad;
	INT		i, r;
	ID		pid = ts_get_pid();

	if ( n < 0 || n > POLL_MAX ) return EX_INVAL;
	if ( n > 0 && !user_ok(ufds, (SZ)n * (SZ)sizeof(T_FSPOLL), TRUE) ) return EX_FAULT;
	k = (T_FSPOLL *)Kmalloc(sizeof(T_FSPOLL) * (SZ)( n + 1 ) + sizeof(BOOL) * (SZ)( n + 1 ));
	if ( k == NULL ) return EX_NOMEM;
	bad = (BOOL *)( k + n + 1 );
	if ( n > 0 ) knl_ua_get(k, ufds, (SZ)n * (SZ)sizeof(T_FSPOLL));
	for ( i = 0; i < n; i++ ) {
		bad[i] = ( k[i].fd >= 0 && !knl_fs_mine(k[i].fd, pid) );
		if ( bad[i] ) k[i].fd = -1;
	}
	r = fs_poll(k, n, tmout);
	if ( r >= 0 ) {
		for ( i = 0; i < n; i++ ) {
			if ( bad[i] ) {
				k[i].revents = FS_POLL_NVAL;
				r++;
			}
		}
		if ( n > 0 ) {
			for ( i = 0; i < n; i++ ) {
				knl_ua_put(&ufds[i].revents, &k[i].revents, sizeof(k[i].revents));
			}
		}
	}
	Kfree(k);
	return r;
}

LOCAL ER svc_fs_link( CONST char *from, CONST char *to )
{
	char	f[FS_PATH_MAX], t[FS_PATH_MAX];
	ER	er = user_path(from, f);

	if ( er < EX_OK ) return er;
	er = user_path(to, t);
	return ( er < EX_OK ) ? er : fs_link(f, t);
}

/*
 * A lock of a descriptor of the caller's (fs_lock): T_FSLOCK taken in and,
 * for FS_LK_GET, given back. A wait is the caller's: a signal ends it.
 */
LOCAL ER svc_fs_lock( INT fd, INT cmd, T_FSLOCK *lk )
{
	T_FSLOCK	k;
	ER		er;

	if ( !fd_mine(fd) ) return EX_BADF;
	if ( !user_ok(lk, sizeof(k), TRUE) ) return EX_FAULT;
	knl_ua_get(&k, lk, sizeof(k));
	er = knl_fs_lock_as(fd, cmd, &k, ts_get_pid());
	if ( er >= EX_OK && ( cmd & 0x0F ) == FS_LK_GET ) knl_ua_put(lk, &k, sizeof(k));
	return er;
}

LOCAL ER svc_fs_mkfifo( CONST char *path, UINT mode )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_mkfifo(p, mode);
}

LOCAL ER svc_fs_symlink( CONST char *target, CONST char *path )
{
	char	t[FS_PATH_MAX], p[FS_PATH_MAX];
	ER	er;

	er = user_cstr(target, t, FS_PATH_MAX);
	if ( er < EX_OK ) return er;
	er = user_path(path, p);
	return ( er < EX_OK ) ? er : fs_symlink(t, p);
}

LOCAL INT svc_fs_readlink( CONST char *path, char *buf, INT max )
{
	char	p[FS_PATH_MAX], t[FS_PATH_MAX];
	INT	n;
	ER	er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( max <= 0 ) return EX_INVAL;
	if ( max > FS_PATH_MAX ) max = FS_PATH_MAX;
	if ( !user_ok(buf, (SZ)max, TRUE) ) return EX_FAULT;
	n = fs_readlink(p, t, max);
	if ( n > 0 ) knl_ua_put(buf, t, (SZ)n);
	return n;
}

LOCAL ER svc_fs_lxstat( CONST char *path, T_FSXSTAT *st )
{
	char		p[FS_PATH_MAX];
	T_FSXSTAT	x;
	ER		er = user_path(path, p);

	if ( er < EX_OK ) return er;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	er = fs_lxstat(p, &x);
	if ( er >= EX_OK ) knl_ua_put(st, &x, sizeof(x));
	return er;
}

LOCAL ER svc_fs_chmod( CONST char *path, UINT mode )
{
	char	p[FS_PATH_MAX];
	ER	er = user_path(path, p);

	return ( er < EX_OK ) ? er : fs_chmod(p, mode);
}

/*
 * A disk reached from its device object's key (design 7.2): the key's
 * rights are all there is to it, so the paths below the disk's root are
 * not looked at as paths of the tree are (knl_fs_path_let); they are
 * copied in and the layer keeps them below the root.
 */
LOCAL INT svc_fs_opn_vol( ID devkey, CONST char *fimpnm, UINT flags )
{
	char	f[FS_FIMPNM_MAX];
	ID	pid = ts_get_pid();
	ER	er;

	if ( pid <= 0 ) return EX_PERM;
	if ( fimpnm == NULL ) return knl_fs_opn_vol_as(devkey, NULL, flags, pid);
	if ( ( er = user_cstr(fimpnm, f, sizeof(f)) ) < EX_OK ) return er;
	return knl_fs_opn_vol_as(devkey, f, flags, pid);
}

LOCAL INT svc_fs_openat( INT vd, CONST char *path, UINT oflags )
{
	char	p[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = user_cstr(path, p, FS_PATH_MAX) ) < EX_OK ) return er;
	return knl_fs_openat_as(vd, p, oflags, ts_get_pid());
}

LOCAL INT svc_fs_openat_mode( INT vd, CONST char *path, UINT oflags, UINT mode )
{
	char	p[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = user_cstr(path, p, FS_PATH_MAX) ) < EX_OK ) return er;
	return knl_fs_openat_mode_as(vd, p, oflags, mode & 07777, ts_get_pid());
}

LOCAL ER svc_fs_statat( INT vd, CONST char *path, T_FSTAT *st )
{
	char	p[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = user_cstr(path, p, FS_PATH_MAX) ) < EX_OK ) return er;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	return UACCESS(fs_statat(vd, p, st));
}

/* mkdirat, rmdirat and unlinkat: one path, the change of the disk */
LOCAL ER at_path( INT vd, CONST char *path, ER (*fn)( INT vd, CONST char *path ) )
{
	char	p[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = user_cstr(path, p, FS_PATH_MAX) ) < EX_OK ) return er;
	return fn(vd, p);
}

LOCAL ER svc_fs_mkdirat( INT vd, CONST char *path ) { return at_path(vd, path, fs_mkdirat); }
LOCAL ER svc_fs_rmdirat( INT vd, CONST char *path ) { return at_path(vd, path, fs_rmdirat); }
LOCAL ER svc_fs_unlinkat( INT vd, CONST char *path ) { return at_path(vd, path, fs_unlinkat); }

LOCAL ER svc_fs_utimeat( INT vd, CONST char *path, UD mtime )
{
	char	p[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = user_cstr(path, p, FS_PATH_MAX) ) < EX_OK ) return er;
	return fs_utimeat(vd, p, mtime);
}

LOCAL ER svc_fs_renameat( INT vd, CONST char *from, CONST char *to )
{
	char	f[FS_PATH_MAX], t[FS_PATH_MAX];
	ER	er;

	if ( !fd_mine(vd) ) return EX_BADF;
	if ( ( er = user_cstr(from, f, FS_PATH_MAX) ) < EX_OK ) return er;
	if ( ( er = user_cstr(to, t, FS_PATH_MAX) ) < EX_OK ) return er;
	return fs_renameat(vd, f, t);
}

LOCAL ER svc_fs_fstatvfs( INT vd, T_FSSTAT *st )
{
	if ( !fd_mine(vd) ) return EX_BADF;
	if ( !user_ok(st, sizeof(*st), TRUE) ) return EX_FAULT;
	return UACCESS(fs_fstatvfs(vd, st));
}

/* How a disk's volume is in use, the calling process's descriptors told apart */
LOCAL ER svc_fs_ref_dev( ID devkey, T_FSRDEV *pk )
{
	ID		pid = ts_get_pid();
	T_FSRDEV	*k;
	ER		er;

	if ( pid <= 0 ) return EX_PERM;
	if ( !user_ok(pk, sizeof(*pk), TRUE) ) return EX_FAULT;
	/* filled under the file layer's lock in the kernel's memory, then copied out */
	k = (T_FSRDEV *)Kmalloc(sizeof(T_FSRDEV));
	if ( k == NULL ) return EX_NOMEM;
	er = knl_fs_ref_dev_as(devkey, k, pid);
	if ( er >= EX_OK ) knl_ua_put(pk, k, sizeof(*k));
	Kfree(k);
	return er;
}

LOCAL ER svc_fs_fsync( INT fd )
{
	return fd_mine(fd) ? fs_fsync(fd) : EX_BADF;
}

LOCAL ER svc_fs_fsearch( INT fd )
{
	return fd_mine(fd) ? fs_fsearch(fd) : EX_BADF;
}

LOCAL const FP fs_svc_tbl[TSN_FS_MAX + 1] = {
	[TSN_NUMBER(TSN_FS_DUP)]	= F(svc_fs_dup),
	[TSN_NUMBER(TSN_FS_PIPE)]	= F(svc_fs_pipe),
	[TSN_NUMBER(TSN_FS_XSTAT)]	= F(svc_fs_xstat),
	[TSN_NUMBER(TSN_FS_FXSTAT)]	= F(svc_fs_fxstat),
	[TSN_NUMBER(TSN_FS_IOCTL)]	= F(svc_fs_ioctl),
	[TSN_NUMBER(TSN_FS_FCNTL)]	= F(svc_fs_fcntl),
	[TSN_NUMBER(TSN_FS_POLL)]	= F(svc_fs_poll),
	[TSN_NUMBER(TSN_FS_LINK)]	= F(svc_fs_link),
	[TSN_NUMBER(TSN_FS_CHMOD)]	= F(svc_fs_chmod),
	[TSN_NUMBER(TSN_FS_SYMLINK)]	= F(svc_fs_symlink),
	[TSN_NUMBER(TSN_FS_READLINK)]	= F(svc_fs_readlink),
	[TSN_NUMBER(TSN_FS_LXSTAT)]	= F(svc_fs_lxstat),
	[TSN_NUMBER(TSN_FS_OPEN)]	= F(svc_fs_open),
	[TSN_NUMBER(TSN_FS_CLOSE)]	= F(svc_fs_close),
	[TSN_NUMBER(TSN_FS_READ)]	= F(svc_fs_read),
	[TSN_NUMBER(TSN_FS_WRITE)]	= F(svc_fs_write),
	[TSN_NUMBER(TSN_FS_LSEEK)]	= F(svc_fs_lseek),
	[TSN_NUMBER(TSN_FS_STAT)]	= F(svc_fs_stat),
	[TSN_NUMBER(TSN_FS_FSTAT)]	= F(svc_fs_fstat),
	[TSN_NUMBER(TSN_FS_FTRUNCATE)]	= F(svc_fs_ftruncate),
	[TSN_NUMBER(TSN_FS_TRUNCATE)]	= F(svc_fs_truncate),
	[TSN_NUMBER(TSN_FS_GETDENTS)]	= F(svc_fs_getdents),
	[TSN_NUMBER(TSN_FS_MKDIR)]	= F(svc_fs_mkdir),
	[TSN_NUMBER(TSN_FS_RMDIR)]	= F(svc_fs_rmdir),
	[TSN_NUMBER(TSN_FS_UNLINK)]	= F(svc_fs_unlink),
	[TSN_NUMBER(TSN_FS_RENAME)]	= F(svc_fs_rename),
	[TSN_NUMBER(TSN_FS_STATVFS)]	= F(svc_fs_statvfs),
	[TSN_NUMBER(TSN_FS_SYNC)]	= F(fs_sync),
	[TSN_NUMBER(TSN_FS_ATTACH_DEV)]	= F(svc_fs_attach_dev),
	[TSN_NUMBER(TSN_FS_DETACH_DEV)]	= F(fs_detach_dev),
	[TSN_NUMBER(TSN_FS_MOUNTS)]	= F(svc_fs_mounts),
	[TSN_NUMBER(TSN_FS_UTIME)]	= F(svc_fs_utime),
	[TSN_NUMBER(TSN_FS_OPN_VOL)]	= F(svc_fs_opn_vol),
	[TSN_NUMBER(TSN_FS_OPENAT)]	= F(svc_fs_openat),
	[TSN_NUMBER(TSN_FS_OPEN_MODE)]	= F(svc_fs_open_mode),
	[TSN_NUMBER(TSN_FS_OPENAT_MODE)] = F(svc_fs_openat_mode),
	[TSN_NUMBER(TSN_FS_STATAT)]	= F(svc_fs_statat),
	[TSN_NUMBER(TSN_FS_MKDIRAT)]	= F(svc_fs_mkdirat),
	[TSN_NUMBER(TSN_FS_RMDIRAT)]	= F(svc_fs_rmdirat),
	[TSN_NUMBER(TSN_FS_UNLINKAT)]	= F(svc_fs_unlinkat),
	[TSN_NUMBER(TSN_FS_UTIMEAT)]	= F(svc_fs_utimeat),
	[TSN_NUMBER(TSN_FS_RENAMEAT)]	= F(svc_fs_renameat),
	[TSN_NUMBER(TSN_FS_FSTATVFS)]	= F(svc_fs_fstatvfs),
	[TSN_NUMBER(TSN_FS_FSYNC)]	= F(svc_fs_fsync),
	[TSN_NUMBER(TSN_FS_REF_DEV)]	= F(svc_fs_ref_dev),
	[TSN_NUMBER(TSN_FS_FSEARCH)]	= F(svc_fs_fsearch),
	[TSN_NUMBER(TSN_FS_PREAD)]	= F(svc_fs_pread),
	[TSN_NUMBER(TSN_FS_PWRITE)]	= F(svc_fs_pwrite),
	[TSN_NUMBER(TSN_FS_READV)]	= F(svc_fs_readv),
	[TSN_NUMBER(TSN_FS_WRITEV)]	= F(svc_fs_writev),
	[TSN_NUMBER(TSN_FS_STATX)]	= F(svc_fs_statx),
	[TSN_NUMBER(TSN_FS_FSTATX)]	= F(svc_fs_fstatx),
	[TSN_NUMBER(TSN_FS_UTIMENS)]	= F(svc_fs_utimens),
	[TSN_NUMBER(TSN_FS_FUTIMENS)]	= F(svc_fs_futimens),
	[TSN_NUMBER(TSN_FS_LOCK)]	= F(svc_fs_lock),
	[TSN_NUMBER(TSN_FS_MKFIFO)]	= F(svc_fs_mkfifo),
};

/* so_ (class 5): peripheral_kernel/network/so_prc.c */
IMPORT const FP knl_so_svc_tbl[TSN_SO_MAX + 1];

/* ---------------------------------------------------------------- drawing, for a process */

/*
 * A drawing environment is handed to a process only through the key of
 * a window it may write (wm_obj_gid), and is its own from then on: what
 * it draws with is looked up here on every call, and a window that has
 * closed takes its environment's use with it. The table is read and
 * written under draw_mtx: processes on other processors open their
 * windows at the same time (the programs the desktop opens at its
 * start), and two that took the same free place unguarded would leave
 * one of them refused everything it draws, its window blank though it
 * had drawn and shown it.
 */
#define GRANT_MAX	32

typedef struct {
	INT	gid;
	ID	pid;
	INT	wid;
	TS_UUID	win;			/* the window object it was given for */
} GRANT;

LOCAL GRANT	grants[GRANT_MAX];

/*
 * Whether a grant still stands: the window object it was given for is
 * there, under the number and with the environment it had. A number
 * and an environment come back for the next window opened, perhaps a
 * window of another process; the object never does.
 */
LOCAL BOOL grant_live( CONST GRANT *g )
{
	return (BOOL)( g->pid != 0 && wm_obj_wid(&g->win) == g->wid && wm_gid(g->wid) == g->gid );
}

/*
 * Environments of memory a process opened (dp_open_mem): the kernel's
 * copy of the process's picture they draw into, and where in the
 * process it is written back as one is closed. Each is its process's
 * alone, and goes with it (knl_dp_prc_end). Under draw_mtx, as the
 * grants are.
 */
#define MEMENV_MAX	8

typedef struct {
	BOOL	used;
	INT	gid;
	ID	pid;
	UW	*px;			/* the kernel's copy, w by h */
	UW	*user;			/* the process's picture */
	INT	pitch, w, h;
} MEMENV;

LOCAL MEMENV	memenv[MEMENV_MAX];
LOCAL ID	draw_mtx;		/* the grants and the environments of memory */

LOCAL BOOL draw_lock( void )
{
	if ( draw_mtx == 0 ) {
		T_CMTX	c;
		ID	id;

		c.exinf = NULL;
		c.mtxatr = TA_INHERIT;
		c.ceilpri = 0;
		id = tk_cre_mtx(&c);
		if ( id <= 0 ) return FALSE;
		/* the first to set it wins; tasks on other processors race here */
		if ( atomic_cmpxchg((UW *)&draw_mtx, (UW)id, 0) == 0 ) {
			id = 0;
		}
		if ( id > 0 ) tk_del_mtx(id);
	}
	return (BOOL)( tk_loc_mtx(draw_mtx, TMO_FEVR) >= E_OK );
}

/* Whether gid is an environment of memory of pid's. Under draw_mtx. */
LOCAL BOOL memenv_mine( ID pid, INT gid )
{
	INT	i;

	for ( i = 0; i < MEMENV_MAX; i++ ) {
		if ( memenv[i].used && memenv[i].gid == gid && memenv[i].pid == pid ) {
			return TRUE;
		}
	}
	return FALSE;
}

LOCAL BOOL granted( INT gid )
{
	ID	pid = ts_get_pid();
	INT	i;

	BOOL	ok;

	if ( pid <= 0 || gid < 0 || !draw_lock() ) {
		return FALSE;
	}
	ok = memenv_mine(pid, gid);
	for ( i = 0; i < GRANT_MAX && !ok; i++ ) {
		ok = (BOOL)( grants[i].pid == pid && grants[i].gid == gid && grant_live(&grants[i]) );
	}
	tk_unl_mtx(draw_mtx);
	return ok;
}

/* A string of the process's, copied in with its terminator; FALSE when it cannot be */
LOCAL BOOL user_str( CONST UB *src, UB *dst, INT max )
{
	INT	i;

	for ( i = 0; i < max; i++ ) {
		if ( ( i == 0 || ( ( (UBINT)( src + i ) ) & ( PAGE_SIZE - 1 ) ) == 0 )
		  && !user_ok(src + i, 1, FALSE) ) {
			return FALSE;
		}
		dst[i] = UACCESS(src[i]);
		if ( dst[i] == 0 ) {
			return TRUE;
		}
	}
	dst[max - 1] = 0;
	return TRUE;
}

/*
 * A string of the process's ending at its nought or (stop) at a line's
 * end, as long as it is: copied in, allocated (*p_out, to be Kfree'd),
 * and its bytes answered; E_MACV when it cannot be read, E_NOMEM.
 */
LOCAL INT user_str_all( CONST UB *src, BOOL stop, UB **p_out )
{
	INT	n = 0;
	UB	c, *d;

	for ( ;; ) {
		if ( ( n == 0 || ( ( (UBINT)( src + n ) ) & ( PAGE_SIZE - 1 ) ) == 0 )
		  && !user_ok(src + n, 1, FALSE) ) {
			return E_MACV;
		}
		c = UACCESS(src[n]);
		if ( c == 0 || ( stop && c == '\n' ) ) {
			break;
		}
		if ( n == 0x7FFFFFFE ) {
			return E_PAR;
		}
		n++;
	}
	d = (UB *)Kmalloc((SZ)n + 1);
	if ( d == NULL ) {
		return E_NOMEM;
	}
	if ( n > 0 ) knl_ua_get(d, src, (SZ)n);
	d[n] = 0;
	*p_out = d;
	return n;
}

/* An item's code of the process's: whole, never longer than MN_CODE_MAX - 1 (E_PAR) */
LOCAL ER user_code( CONST UB *src, UB *dst )
{
	INT	i;

	for ( i = 0; i < MN_CODE_MAX; i++ ) {
		if ( ( i == 0 || ( ( (UBINT)( src + i ) ) & ( PAGE_SIZE - 1 ) ) == 0 )
		  && !user_ok(src + i, 1, FALSE) ) {
			return E_MACV;
		}
		dst[i] = UACCESS(src[i]);
		if ( dst[i] == 0 ) {
			return E_OK;
		}
	}
	return E_PAR;
}

LOCAL ER user_rect( CONST T_DPRECT *r, T_DPRECT *out )
{
	if ( !user_ok(r, sizeof(*r), FALSE) ) {
		return E_MACV;
	}
	knl_ua_get(out, r, sizeof(*out));
	return E_OK;
}

LOCAL ER svc_dp_fill_rect( INT gid, CONST T_DPRECT *r, UW colour )
{
	T_DPRECT	k;

	if ( !granted(gid) ) return E_ID;
	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	return dp_fill_rect(gid, &k, colour);
}

LOCAL ER svc_dp_frame_rect( INT gid, CONST T_DPRECT *r, UW colour, INT width )
{
	T_DPRECT	k;

	if ( !granted(gid) ) return E_ID;
	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	return dp_frame_rect(gid, &k, colour, width);
}

LOCAL ER svc_dp_line( INT gid, INT x0, INT y0, INT x1, INT y1, UW colour )
{
	if ( !granted(gid) ) return E_ID;
	return dp_line(gid, x0, y0, x1, y1, colour);
}

LOCAL ER svc_dp_put_argb( INT gid, INT x, INT y, CONST UW *pixels, INT pitch, INT w, INT h,
			  UW clear )
{
	if ( !granted(gid) ) return E_ID;
	if ( w <= 0 || h <= 0 || pitch < w ) return E_PAR;
	if ( !user_ok(pixels, (SZ)pitch * ( h - 1 ) * 4 + (SZ)w * 4, FALSE) ) return E_MACV;
	return UACCESS(dp_put_argb(gid, x, y, pixels, pitch, w, h, clear));
}

#define TEXT_MAX	512

/*
 * A process's letters: the face set to their size and put back as it
 * was, all while the font layer is held, so that the kernel's own
 * drawing never finds the face set to a process's size. gid below zero
 * measures.
 */
LOCAL INT text_as( INT gid, ID fid, INT x, INT y, CONST UB *t, UW colour, INT px )
{
	T_FNSTATE	st;
	INT		r;

	fn_hold();
	(void)fn_state_get(fid, &st);
	if ( px > 0 ) (void)fn_set_size(fid, px);
	r = ( gid >= 0 ) ? fn_draw(gid, fid, x, y, t, colour) : fn_width(fid, t);
	(void)fn_state_set(fid, &st);
	fn_release();
	return r;
}

/* Letters in the system's face, px tall; how far they reached */
LOCAL INT svc_dp_text( INT gid, INT x, INT y, CONST UB *utf8, UW colour, INT px )
{
	UB	t[TEXT_MAX];
	ID	fid = fn_system();

	if ( !granted(gid) ) return E_ID;
	if ( !user_str(utf8, t, sizeof(t)) ) return E_MACV;
	if ( fid <= 0 ) return E_NOEXS;
	return text_as(gid, fid, x, y, t, colour, px);
}

LOCAL INT svc_dp_text_width( CONST UB *utf8, INT px )
{
	UB	t[TEXT_MAX];
	ID	fid = fn_system();

	if ( !user_str(utf8, t, sizeof(t)) ) return E_MACV;
	if ( fid <= 0 ) return E_NOEXS;
	return text_as(-1, fid, 0, 0, t, 0, px);
}

#define TAD_DRAW_MAX	( 1024 * 1024 )

/*
 * A figure drawn at (ox, oy) inside `clip`, the paper left as it is. The
 * bytes are taken into the kernel first: the process may change its own
 * while they are read.
 */
LOCAL ER svc_dp_draw_tad( INT gid, CONST T_DPRECT *clip, INT ox, INT oy,
			  CONST UB *xml, SZ len )
{
	T_DPRECT	r;
	T_TAD		*doc;
	T_TVFIG		*f;
	UB		*copy;
	ER		er;

	if ( !granted(gid) ) return E_ID;
	if ( len <= 0 || len > TAD_DRAW_MAX ) return E_PAR;
	if ( !user_ok(clip, sizeof(*clip), FALSE) || !user_ok(xml, len, FALSE) ) return E_MACV;
	knl_ua_get(&r, clip, sizeof(r));
	if ( r.right <= r.left || r.bottom <= r.top ) return E_OK;
	copy = (UB *)Kmalloc(len);
	if ( copy == NULL ) return E_NOMEM;
	knl_ua_get(copy, xml, len);
	er = tad_parse(copy, len, NULL, &doc);
	if ( er >= E_OK ) {
		if ( tv_kind(doc) == TV_KIND_FIG && ( er = tv_fig(doc, &f) ) >= E_OK ) {
			T_FNSTATE	st;
			ID		fid = fn_system();

			/* the faces the figure's words set, put back for the kernel's own drawing */
			fn_hold();
			(void)fn_state_get(fid, &st);
			er = tv_fig_draw(gid, f, &r, r.left - ox, r.top - oy, doc, TAD_COL_NONE);
			(void)fn_state_set(fid, &st);
			fn_release();
			tv_fig_free(f);
		} else if ( er >= E_OK ) {
			er = E_PAR;		/* not a figure */
		}
		tad_free(doc);
	}
	Kfree(copy);
	return er;
}

/* The drawing environment of a window, from a key that may write it */
LOCAL INT svc_wm_obj_gid( ID key )
{
	TS_UUID	u;
	ID	pid = ts_get_pid();
	INT	wid, gid, i, free = -1;
	ER	er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);

	if ( er < E_OK ) return er;
	if ( pid <= 0 ) return E_OBJ;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;		/* not a window: nothing to draw in */
	gid = wm_gid(wid);
	if ( gid < 0 ) return gid;
	if ( !draw_lock() ) return E_SYS;
	for ( i = 0; i < GRANT_MAX; i++ ) {
		if ( grants[i].pid == pid && grants[i].gid == gid && grants[i].wid == wid
		  && ts_uuid_cmp(&grants[i].win, &u) == 0 ) {
			tk_unl_mtx(draw_mtx);
			return gid;
		}
		/* a slot whose window has gone may be taken again */
		if ( free < 0 && !grant_live(&grants[i]) ) {
			free = i;
		}
	}
	if ( free >= 0 ) {
		grants[free].gid = gid;
		grants[free].pid = pid;
		grants[free].wid = wid;
		grants[free].win = u;
	}
	tk_unl_mtx(draw_mtx);
	return ( free >= 0 ) ? gid : E_LIMIT;
}

/* What was drawn in a window, shown: the rectangle of its work area, or all of it */
/*
 * Parts of a panel the key may write, copied whole after its last ones
 * (wm_panel_clone, include/ts/uapp.h): map[k] the number of the copy of
 * part first + k. The map is the caller's, n of them.
 */
LOCAL INT svc_wm_panel_clone( ID key, INT first, INT n, INT *map )
{
	TS_UUID	u;
	INT	*m, res;
	ER	er;

	if ( n <= 0 || (SZ)n > (SZ)( 0x7FFFFFFF / sizeof(INT) ) ) {
		return E_PAR;
	}
	if ( !user_ok(map, (SZ)n * (SZ)sizeof(INT), TRUE) ) {
		return E_MACV;
	}
	er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);
	if ( er < E_OK ) {
		return er;
	}
	m = (INT *)Kmalloc((SZ)n * (SZ)sizeof(INT));
	if ( m == NULL ) {
		return E_NOMEM;
	}
	res = wm_obj_panel_clone(&u, first, n, m);
	if ( res >= 0 ) {
		knl_ua_put(map, m, (SZ)n * (SZ)sizeof(INT));
	}
	Kfree(m);
	return res;
}

LOCAL ER svc_wm_obj_flush( ID key, CONST T_DPRECT *r )
{
	TS_UUID		u;
	T_DPRECT	k;
	T_WMWIN		w;
	INT		wid;
	ER		er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);

	if ( er < E_OK ) return er;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	if ( r != NULL ) {
		if ( user_rect(r, &k) < E_OK ) return E_MACV;
	} else if ( wm_ref(wid, &w) >= E_OK ) {
		k.left = 0;
		k.top = 0;
		k.right = w.work.right - w.work.left;
		k.bottom = w.work.bottom - w.work.top;
	} else {
		return E_OBJ;
	}
	(void)wm_damage(wid, &k);
	wm_mark_drawn(wid);
	return wm_update();
}

/*
 * A surface the process draws its window's work area in, mapped into the
 * process (wm_surf_get); from a key that may write the window
 */
LOCAL ER svc_wm_obj_surf( ID key, T_WMSURF *s )
{
	TS_UUID		u;
	T_WMSURF	k;
	ID		pid = ts_get_pid();
	INT		wid;
	ER		er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);

	if ( er < E_OK ) return er;
	if ( pid <= 0 ) return E_OBJ;
	if ( !user_ok(s, sizeof(*s), TRUE) ) return E_MACV;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	er = wm_surf_get(wid, pid, &k);
	if ( er >= E_OK ) knl_ua_put(s, &k, sizeof(k));
	return er;
}

/* Rectangles of the work area drawn in the surface, put in the window and shown */
LOCAL ER svc_wm_obj_put( ID key, CONST T_DPRECT *r, INT n )
{
	TS_UUID		u;
	T_DPRECT	k[WM_PUT_MAX];
	ID		pid = ts_get_pid();
	INT		wid;
	ER		er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);

	if ( er < E_OK ) return er;
	if ( pid <= 0 ) return E_OBJ;
	if ( n <= 0 || n > WM_PUT_MAX ) return E_PAR;
	if ( !user_ok(r, (SZ)n * (SZ)sizeof(T_DPRECT), FALSE) ) return E_MACV;
	knl_ua_get(k, r, (SZ)n * (SZ)sizeof(T_DPRECT));
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	er = wm_surf_put(wid, pid, k, n);
	if ( er < E_OK ) return er;
	return wm_update();
}

#define IMG_FILE_MAX	( 32 * 1024 * 1024 )

/*
 * A picture file (PNG, JPEG or BMP) turned into 0x00rrggbb pixels in the
 * process's buffer, row after row. With no buffer, or one of fewer than
 * w * h pixels, only the size is said; the second is E_LIMIT.
 */
LOCAL ER svc_dp_img_decode( CONST UB *data, SZ size, UW *px, SZ maxpx, INT *p_w, INT *p_h )
{
	UB	*copy;
	UW	*pix = NULL;
	INT	w = 0, h = 0;
	ER	er;

	if ( size <= 0 || size > IMG_FILE_MAX || maxpx < 0 ) return E_PAR;
	if ( !user_ok(data, size, FALSE) || !user_ok(p_w, sizeof(INT), TRUE)
	  || !user_ok(p_h, sizeof(INT), TRUE) ) return E_MACV;
	if ( px != NULL && !user_ok(px, maxpx * (SZ)sizeof(UW), TRUE) ) return E_MACV;
	copy = (UB *)Kmalloc(size);
	if ( copy == NULL ) return E_NOMEM;
	knl_ua_get(copy, data, size);
	er = img_size(copy, size, &w, &h);
	if ( er >= E_OK && px != NULL ) {
		if ( (SZ)w * h > maxpx ) {
			er = E_LIMIT;
		} else if ( ( er = img_decode(copy, size, &pix, &w, &h) ) >= E_OK ) {
			knl_ua_put(px, pix, (SZ)w * h * (SZ)sizeof(UW));
			Kfree(pix);
		}
	}
	Kfree(copy);
	if ( er >= E_OK || er == E_LIMIT ) {
		knl_ua_put(p_w, &w, sizeof(w));
		knl_ua_put(p_h, &h, sizeof(h));
	}
	return er;
}

/* ---------------------------------------------------------------- the drawing of documents in a process */

/*
 * The calls the drawing of documents and figures makes when it is
 * linked into a process (include/ts/tvport.h, design 11.11): each is the
 * kernel's function of the same name on the environment of a window the
 * process has, what it passes taken into the kernel first.
 */
#define SVC_PTS_ROOM	64		/* the points of a polygon kept on the stack, more taken from the heap */
#define SVC_TEXT_ROOM	256		/* the bytes of words kept on the stack */
#define SVC_FACES_MAX	4096		/* the bytes of a list of face names */

LOCAL ER svc_dp_set_visible( INT gid, CONST T_DPRECT *r )
{
	T_DPRECT	k;

	if ( !granted(gid) ) return E_ID;
	if ( r == NULL ) return E_PAR;
	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	return dp_set_visible(gid, &k);
}

LOCAL ER svc_dp_ref( INT gid, T_DPENV *env )
{
	T_DPENV	k;
	ER	er;

	if ( !granted(gid) ) return E_ID;
	if ( env == NULL ) return E_PAR;
	if ( !user_ok(env, sizeof(*env), TRUE) ) return E_MACV;
	er = dp_ref(gid, &k);
	if ( er >= E_OK ) knl_ua_put(env, &k, sizeof(k));
	return er;
}

LOCAL ER svc_dp_set_mode( INT gid, UINT mode )
{
	if ( !granted(gid) ) return E_ID;
	if ( mode != DP_MODE_COPY && mode != DP_MODE_XOR && mode != DP_MODE_AND ) return E_PAR;
	return dp_set_mode(gid, mode);
}

LOCAL ER svc_dp_put_pixel( INT gid, INT x, INT y, UW colour )
{
	if ( !granted(gid) ) return E_ID;
	return dp_put_pixel(gid, x, y, colour);
}

/*
 * A pattern of the process's taken in: a tile's pixels and its mask
 * copied into the kernel's heap, freed with pat_done
 */
LOCAL ER user_pat( CONST T_DPPAT *u, T_DPPAT *k )
{
	SZ	n, m;
	UW	*tile = NULL, *mask = NULL;

	if ( u == NULL ) return E_PAR;
	if ( !user_ok(u, sizeof(*u), FALSE) ) return E_MACV;
	knl_ua_get(k, u, sizeof(*k));
	if ( k->kind != DP_PAT_TILE ) {
		k->tile = NULL;
		k->mask = NULL;
		return ( k->kind == DP_PAT_TONE ) ? E_OK : E_PAR;
	}
	if ( k->hs <= 0 || k->vs <= 0 || k->tile == NULL ) return E_PAR;
	n = (SZ)k->hs * k->vs;
	m = (SZ)( ( k->hs + 31 ) / 32 ) * k->vs;
	if ( !user_ok(k->tile, n * (SZ)sizeof(UW), FALSE)
	  || ( k->mask != NULL && !user_ok(k->mask, m * (SZ)sizeof(UW), FALSE) ) ) return E_MACV;
	tile = (UW *)Kmalloc(n * (SZ)sizeof(UW));
	if ( k->mask != NULL ) mask = (UW *)Kmalloc(m * (SZ)sizeof(UW));
	if ( tile == NULL || ( k->mask != NULL && mask == NULL ) ) {
		if ( tile != NULL ) Kfree(tile);
		if ( mask != NULL ) Kfree(mask);
		return E_NOMEM;
	}
	knl_ua_get(tile, k->tile, n * (SZ)sizeof(UW));
	if ( mask != NULL ) knl_ua_get(mask, k->mask, m * (SZ)sizeof(UW));
	k->tile = tile;
	k->mask = mask;
	return E_OK;
}

LOCAL void pat_done( T_DPPAT *k )
{
	if ( k->kind == DP_PAT_TILE ) {
		if ( k->tile != NULL ) Kfree((void *)k->tile);
		if ( k->mask != NULL ) Kfree((void *)k->mask);
	}
}

/* The points of a polygon taken in: into room when they fit, else the heap (freed by the caller when not room) */
LOCAL ER user_pts( CONST T_DPPOINT *p, INT n, T_DPPOINT *room, T_DPPOINT **p_k )
{
	T_DPPOINT	*k = room;

	if ( n <= 0 || p == NULL ) return E_PAR;
	if ( !user_ok(p, (SZ)n * (SZ)sizeof(T_DPPOINT), FALSE) ) return E_MACV;
	if ( n > SVC_PTS_ROOM ) {
		k = (T_DPPOINT *)Kmalloc((SZ)n * (SZ)sizeof(T_DPPOINT));
		if ( k == NULL ) return E_NOMEM;
	}
	knl_ua_get(k, p, (SZ)n * (SZ)sizeof(T_DPPOINT));
	*p_k = k;
	return E_OK;
}

LOCAL ER svc_dp_fill_poly( INT gid, CONST T_DPPOINT *p, INT n, UINT rule, CONST T_DPPAT *pat )
{
	T_DPPOINT	room[SVC_PTS_ROOM], *k = NULL;
	T_DPPAT		kp;
	ER		er;

	if ( !granted(gid) ) return E_ID;
	if ( ( er = user_pts(p, n, room, &k) ) < E_OK ) return er;
	if ( ( er = user_pat(pat, &kp) ) >= E_OK ) {
		er = dp_fill_poly(gid, k, n, rule, &kp);
		pat_done(&kp);
	}
	if ( k != room ) Kfree(k);
	return er;
}

LOCAL ER svc_dp_draw_poly( INT gid, CONST T_DPPOINT *p, INT n, BOOL closed, INT width, UINT kind,
			   CONST T_DPPAT *pat )
{
	T_DPPOINT	room[SVC_PTS_ROOM], *k = NULL;
	T_DPPAT		kp;
	ER		er;

	if ( !granted(gid) ) return E_ID;
	if ( ( er = user_pts(p, n, room, &k) ) < E_OK ) return er;
	if ( ( er = user_pat(pat, &kp) ) >= E_OK ) {
		er = dp_draw_poly(gid, k, n, closed, width, kind, &kp);
		pat_done(&kp);
	}
	if ( k != room ) Kfree(k);
	return er;
}

LOCAL ER svc_dp_line_wide( INT gid, INT x0, INT y0, INT x1, INT y1, INT width, UINT kind,
			   CONST T_DPPAT *pat )
{
	T_DPPAT	kp;
	ER	er;

	if ( !granted(gid) ) return E_ID;
	if ( ( er = user_pat(pat, &kp) ) < E_OK ) return er;
	er = dp_line_wide(gid, x0, y0, x1, y1, width, kind, &kp);
	pat_done(&kp);
	return er;
}

LOCAL ER svc_dp_frame_oval( INT gid, CONST T_DPRECT *r, INT width, CONST T_DPPAT *pat )
{
	T_DPRECT	k;
	T_DPPAT		kp;
	ER		er;

	if ( !granted(gid) ) return E_ID;
	if ( r == NULL ) return E_PAR;
	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	if ( ( er = user_pat(pat, &kp) ) < E_OK ) return er;
	er = dp_frame_oval(gid, &k, width, &kp);
	pat_done(&kp);
	return er;
}

LOCAL ER svc_dp_put_image( INT gid, CONST T_DPRECT *box, CONST UW *px, INT pw, INT ph, INT pitch,
			   UW clear )
{
	T_DPRECT	k;

	if ( !granted(gid) ) return E_ID;
	if ( box == NULL || px == NULL || pw <= 0 || ph <= 0 || pitch < pw ) return E_PAR;
	if ( user_rect(box, &k) < E_OK ) return E_MACV;
	if ( !user_ok(px, (SZ)pitch * ( ph - 1 ) * 4 + (SZ)pw * 4, FALSE) ) return E_MACV;
	return UACCESS(dp_put_image(gid, &k, px, pw, ph, pitch, clear));
}

LOCAL INT svc_dp_scale( INT gid )
{
	if ( !granted(gid) ) return E_ID;
	return dp_scale(gid);
}

/*
 * An environment of memory for a process: the picture taken into the
 * kernel as it is, and drawn into there until dp_close writes it back
 */
LOCAL INT svc_dp_open_mem( CONST T_DPBMP *bmp )
{
	T_DPBMP	k, kb;
	ID	pid = ts_get_pid();
	SZ	span;
	INT	i, y, gid, slot = -1;
	UW	*px;

	if ( pid <= 0 ) return E_OBJ;
	if ( !user_ok(bmp, sizeof(*bmp), FALSE) ) return E_MACV;
	knl_ua_get(&k, bmp, sizeof(k));
	if ( k.px == NULL || k.w <= 0 || k.h <= 0 || k.w > DP_MEM_MAX / k.h
	  || k.pitch < k.w * 4 || ( k.pitch & 3 ) != 0 ) {
		return E_PAR;
	}
	span = (SZ)k.pitch * ( k.h - 1 ) + (SZ)k.w * 4;
	if ( !user_ok(k.px, span, TRUE) ) return E_MACV;
	px = (UW *)Kmalloc((SZ)k.w * k.h * sizeof(UW));
	if ( px == NULL ) return E_NOMEM;
	for ( y = 0; y < k.h; y++ ) {
		knl_ua_get(px + (SZ)y * k.w, (CONST UB *)k.px + (SZ)y * k.pitch, (SZ)k.w * 4);
	}
	kb.px = px;
	kb.pitch = k.w * 4;
	kb.w = k.w;
	kb.h = k.h;
	if ( !draw_lock() ) {
		Kfree(px);
		return E_SYS;
	}
	for ( i = 0; i < MEMENV_MAX; i++ ) {
		if ( !memenv[i].used ) {
			slot = i;
			break;
		}
	}
	gid = ( slot < 0 ) ? E_LIMIT : dp_open_mem(&kb);
	if ( gid < 0 ) {
		tk_unl_mtx(draw_mtx);
		Kfree(px);
		return gid;
	}
	memenv[slot].used = TRUE;
	memenv[slot].gid = gid;
	memenv[slot].pid = pid;
	memenv[slot].px = px;
	memenv[slot].user = k.px;
	memenv[slot].pitch = k.pitch;
	memenv[slot].w = k.w;
	memenv[slot].h = k.h;
	tk_unl_mtx(draw_mtx);
	return gid;
}

/* One taken out of the table, its environment closed; the slot is the caller's to read */
LOCAL void memenv_drop( MEMENV *m )
{
	(void)dp_close(m->gid);
	m->used = FALSE;
}

/* An environment of memory of the process's closed, and its picture written back */
LOCAL ER svc_dp_close( INT gid )
{
	MEMENV	m;
	ID	pid = ts_get_pid();
	INT	i, y;
	ER	er = E_ID;

	if ( pid <= 0 ) return E_ID;
	if ( !draw_lock() ) return E_SYS;
	for ( i = 0; i < MEMENV_MAX; i++ ) {
		if ( memenv[i].used && memenv[i].gid == gid && memenv[i].pid == pid ) {
			m = memenv[i];
			memenv_drop(&memenv[i]);
			er = E_OK;
			break;
		}
	}
	tk_unl_mtx(draw_mtx);
	if ( er < E_OK ) return er;
	if ( !user_ok(m.user, (SZ)m.pitch * ( m.h - 1 ) + (SZ)m.w * 4, TRUE) ) {
		er = E_MACV;			/* its picture is not there any more */
	} else {
		for ( y = 0; y < m.h; y++ ) {
			knl_ua_put((UB *)m.user + (SZ)y * m.pitch, m.px + (SZ)y * m.w, (SZ)m.w * 4);
		}
	}
	Kfree(m.px);
	return er;
}

/* The environments of memory of a process that has ended, let go of */
EXPORT void knl_dp_prc_end( ID pid )
{
	UW	*gone[MEMENV_MAX];
	INT	i, n = 0;

	if ( pid <= 0 || !draw_lock() ) return;
	for ( i = 0; i < MEMENV_MAX; i++ ) {
		if ( memenv[i].used && memenv[i].pid == pid ) {
			gone[n++] = memenv[i].px;
			memenv_drop(&memenv[i]);
		}
	}
	tk_unl_mtx(draw_mtx);
	for ( i = 0; i < n; i++ ) {
		Kfree(gone[i]);
	}
}

#ifdef USE_KTEST
/* How many environments of memory processes hold now, for the tests */
EXPORT INT knl_dp_mem_count( void )
{
	INT	i, n = 0;

	if ( !draw_lock() ) return E_SYS;
	for ( i = 0; i < MEMENV_MAX; i++ ) {
		if ( memenv[i].used ) n++;
	}
	tk_unl_mtx(draw_mtx);
	return n;
}
#endif

LOCAL ID svc_fn_system( void )
{
	ID	fid = fn_system();

	return ( fid > 0 ) ? fid : E_NOEXS;
}

LOCAL ID svc_fn_find_style( CONST UB *names, UINT want, UINT *p_has )
{
	UB	*k;
	UINT	has = 0;
	ID	fid;

	if ( names == NULL ) return E_PAR;
	if ( p_has != NULL && !user_ok(p_has, sizeof(*p_has), TRUE) ) return E_MACV;
	k = (UB *)Kmalloc(SVC_FACES_MAX);
	if ( k == NULL ) return E_NOMEM;
	if ( !user_str(names, k, SVC_FACES_MAX) ) {
		Kfree(k);
		return E_MACV;
	}
	fid = fn_find_style(k, want, &has);
	Kfree(k);
	if ( p_has != NULL ) knl_ua_put(p_has, &has, sizeof(has));
	return fid;
}

/* The faces in use: how many, the one at a place among them, and what one is called */
LOCAL INT svc_fn_nface( void )
{
	return fn_nface();
}

LOCAL ID svc_fn_face_at( INT i )
{
	ID	fid = fn_face_at(i);

	return ( fid > 0 ) ? fid : E_NOEXS;
}

#define SVC_FAMILY_MAX	256		/* the longest name of a family given back */

LOCAL INT svc_fn_family( ID fid, UB *buf, INT max )
{
	UB	k[SVC_FAMILY_MAX];
	INT	n;

	if ( buf == NULL || max <= 0 ) return E_PAR;
	if ( max > SVC_FAMILY_MAX ) max = SVC_FAMILY_MAX;
	if ( !user_ok(buf, max, TRUE) ) return E_MACV;
	n = fn_family(fid, k, max);
	if ( n < 0 ) return n;
	if ( n >= max ) n = max - 1;
	k[n] = 0;
	knl_ua_put(buf, k, (SZ)n + 1);
	return n;
}

#ifdef USE_UITEST
/*
 * Where the time of the letters of processes goes, for a measurement:
 * taking the layer, setting the face as the process keeps it and back,
 * and the drawing or measuring itself. Said every FNM_EVERY calls.
 */
#define FNM_EVERY	1000
LOCAL UD	fnm_n, fnm_hold, fnm_set, fnm_op, fnm_back, fnm_all;

LOCAL UD fnm_now( void )
{
	UD	t = 0;

	(void)ts_get_mono(&t);
	return t;
}

LOCAL void fnm_say( void )
{
	if ( ++fnm_n < FNM_EVERY ) return;
	tm_printf((UB *)"fnsvc: %d calls all %d us hold %d set %d op %d back %d\n", (INT)fnm_n,
		  (INT)( fnm_all / 1000 ), (INT)( fnm_hold / 1000 ), (INT)( fnm_set / 1000 ),
		  (INT)( fnm_op / 1000 ), (INT)( fnm_back / 1000 ));
	fnm_n = fnm_hold = fnm_set = fnm_op = fnm_back = fnm_all = 0;
}
#define FNM_MARK(v)	UD v = fnm_now()
#define FNM_ADD(acc, from)	( (acc) += fnm_now() - (from) )
#else
#define FNM_MARK(v)
#define FNM_ADD(acc, from)
#endif

/*
 * Letters of a process: the face set as the process keeps it for as
 * long as they are drawn or measured, and put back after, all while the
 * layer is held (as text_as does for dp_text)
 */
LOCAL INT svc_fn_dra_txt( T_FNTXT *pk )
{
	T_FNTXT		k;
	T_FNSTATE	was;
	UB		room[SVC_TEXT_ROOM], *t = room;
	INT		r = E_PAR;
	BOOL		draws;

	if ( pk == NULL ) return E_PAR;
	if ( !user_ok(pk, sizeof(*pk), TRUE) ) return E_MACV;
	knl_ua_get(&k, pk, sizeof(k));
	if ( k.op < FN_OP_DRAW || k.op > FN_OP_HAS_VERT ) return E_PAR;
	draws = (BOOL)( k.op == FN_OP_DRAW || k.op == FN_OP_VDRAW );
	if ( draws && !granted(k.gid) ) return E_ID;
	if ( k.st.px < 0 || k.st.px > 512 || k.st.xpx < 0 || k.st.xpx > 1024
	  || k.st.angle < 0 || k.st.angle >= 360 ) return E_PAR;
	t[0] = 0;
	if ( k.op != FN_OP_METRICS && k.op != FN_OP_HAS_VERT ) {
		if ( k.len < 0 || ( k.len > 0 && k.text == NULL ) ) return E_PAR;
		if ( k.len > 0 && !user_ok(k.text, k.len, FALSE) ) return E_MACV;
		if ( k.len >= SVC_TEXT_ROOM ) {
			t = (UB *)Kmalloc((SZ)k.len + 1);
			if ( t == NULL ) return E_NOMEM;
		}
		if ( k.len > 0 ) knl_ua_get(t, k.text, k.len);
		t[k.len] = 0;
	}
	FNM_MARK(m0);
	fn_hold();
	FNM_ADD(fnm_hold, m0);
	if ( fn_state_get(k.fid, &was) < E_OK ) {
		fn_release();
		if ( t != room ) Kfree(t);
		return E_ID;
	}
	FNM_MARK(m1);
	if ( k.st.px > 0 && fn_state_set(k.fid, &k.st) < E_OK ) {
		(void)fn_state_set(k.fid, &was);
		fn_release();
		if ( t != room ) Kfree(t);
		return E_OBJ;
	}
	FNM_ADD(fnm_set, m1);
	FNM_MARK(m2);
	switch ( k.op ) {
	case FN_OP_DRAW:	r = fn_draw(k.gid, k.fid, k.x, k.y, t, k.colour);	break;
	case FN_OP_WIDTH:	r = fn_width(k.fid, t);					break;
	case FN_OP_VDRAW:	r = fn_vdraw(k.gid, k.fid, k.x, k.y, t, k.colour);	break;
	case FN_OP_VWIDTH:	r = fn_vwidth(k.fid, t);				break;
	case FN_OP_EXTENT:	r = fn_extent(k.fid, t, &k.above, &k.below);		break;
	case FN_OP_FIT:		r = fn_fit(k.fid, t, k.width);				break;
	case FN_OP_METRICS:	r = fn_metrics(k.fid, &k.met);				break;
	case FN_OP_HAS_VERT:	r = fn_has_vert(k.fid, k.cp) ? 1 : 0;			break;
	default:		break;
	}
	FNM_ADD(fnm_op, m2);
	FNM_MARK(m3);
	(void)fn_state_set(k.fid, &was);
	FNM_ADD(fnm_back, m3);
	fn_release();
	if ( t != room ) Kfree(t);
#ifdef USE_UITEST
	FNM_ADD(fnm_all, m0);
	fnm_say();
#endif
	if ( k.op == FN_OP_EXTENT ) {
		knl_ua_put(&pk->above, &k.above, sizeof(k.above));
		knl_ua_put(&pk->below, &k.below, sizeof(k.below));
	} else if ( k.op == FN_OP_METRICS ) {
		knl_ua_put(&pk->met, &k.met, sizeof(k.met));
	}
	return r;
}

LOCAL const FP dp_svc_tbl[TSN_DP_MAX + 1] = {
	[TSN_NUMBER(TSN_DP_FILL_RECT)]	= F(svc_dp_fill_rect),
	[TSN_NUMBER(TSN_DP_FRAME_RECT)]	= F(svc_dp_frame_rect),
	[TSN_NUMBER(TSN_DP_LINE)]	= F(svc_dp_line),
	[TSN_NUMBER(TSN_DP_PUT_ARGB)]	= F(svc_dp_put_argb),
	[TSN_NUMBER(TSN_DP_TEXT)]	= F(svc_dp_text),
	[TSN_NUMBER(TSN_DP_TEXT_WIDTH)]	= F(svc_dp_text_width),
	[TSN_NUMBER(TSN_DP_DRAW_TAD)]	= F(svc_dp_draw_tad),
	[TSN_NUMBER(TSN_DP_IMG_DECODE)]	= F(svc_dp_img_decode),
	[TSN_NUMBER(TSN_DP_SET_VISIBLE)] = F(svc_dp_set_visible),
	[TSN_NUMBER(TSN_DP_REF)]	= F(svc_dp_ref),
	[TSN_NUMBER(TSN_DP_SET_MODE)]	= F(svc_dp_set_mode),
	[TSN_NUMBER(TSN_DP_PUT_PIXEL)]	= F(svc_dp_put_pixel),
	[TSN_NUMBER(TSN_DP_FILL_POLY)]	= F(svc_dp_fill_poly),
	[TSN_NUMBER(TSN_DP_DRAW_POLY)]	= F(svc_dp_draw_poly),
	[TSN_NUMBER(TSN_DP_LINE_WIDE)]	= F(svc_dp_line_wide),
	[TSN_NUMBER(TSN_DP_FRAME_OVAL)]	= F(svc_dp_frame_oval),
	[TSN_NUMBER(TSN_DP_PUT_IMAGE)]	= F(svc_dp_put_image),
	[TSN_NUMBER(TSN_DP_SCALE)]	= F(svc_dp_scale),
	[TSN_NUMBER(TSN_FN_SYSTEM)]	= F(svc_fn_system),
	[TSN_NUMBER(TSN_FN_FIND_STYLE)]	= F(svc_fn_find_style),
	[TSN_NUMBER(TSN_FN_DRA_TXT)]	= F(svc_fn_dra_txt),
	[TSN_NUMBER(TSN_DP_OPEN_MEM)]	= F(svc_dp_open_mem),
	[TSN_NUMBER(TSN_DP_CLOSE)]	= F(svc_dp_close),
	[TSN_NUMBER(TSN_FN_NFACE)]	= F(svc_fn_nface),
	[TSN_NUMBER(TSN_FN_FACE_AT)]	= F(svc_fn_face_at),
	[TSN_NUMBER(TSN_FN_FAMILY)]	= F(svc_fn_family),
};

LOCAL UB svc_wm_key_char( UINT code, UINT mods )
{
	return wm_key_char(code, mods);
}

/*
 * Menus for a process. A menu is the process's that made it (the menu
 * keeps it, knl_mn_owner); one whose process has ended is let go of when
 * the next is made.
 */
IMPORT ID   knl_mn_owner( ID mid );		/* outer_kernel/wm/mn.c */
IMPORT void knl_mn_set_owner( ID mid, ID pid );
IMPORT void knl_mn_reap( BOOL (*gone)( ID pid ) );

LOCAL BOOL mn_mine( ID mid )
{
	ID	pid = knl_mn_owner(mid);

	return (BOOL)( pid > 0 && pid == ts_get_pid() );
}

LOCAL BOOL mn_prc_gone( ID pid )
{
	T_RPRC	r;

	return (BOOL)( ts_ref_prc(pid, &r) < E_OK );
}

LOCAL ER svc_mn_cre_men( CONST TS_UUID *def, ID *p_mid )
{
	TS_UUID	d;
	ID	mid;
	ER	er;

	if ( !user_ok(def, sizeof(*def), FALSE) || !user_ok(p_mid, sizeof(*p_mid), TRUE) ) {
		return E_MACV;
	}
	knl_mn_reap(mn_prc_gone);		/* those whose process has gone */
	knl_ua_get(&d, def, sizeof(d));
	er = mn_cre_men(&d, &mid);
	if ( er < E_OK ) {
		return er;
	}
	knl_mn_set_owner(mid, ts_get_pid());
	knl_ua_put(p_mid, &mid, sizeof(mid));
	return E_OK;
}

LOCAL ER svc_mn_del_men( ID mid )
{
	if ( !mn_mine(mid) ) return E_ID;
	return mn_del_men(mid);
}

/* A definition named by the process, or none */
LOCAL ER user_def( CONST TS_UUID *def, TS_UUID *out, CONST TS_UUID **p )
{
	*p = NULL;
	if ( def != NULL ) {
		if ( !user_ok(def, sizeof(*def), FALSE) ) return E_MACV;
		knl_ua_get(out, def, sizeof(*out));
		*p = out;
	}
	return E_OK;
}

LOCAL INT svc_mn_chg_atr( ID mid, CONST TS_UUID *def, CONST char *code, UINT atr )
{
	TS_UUID		d;
	CONST TS_UUID	*pd;
	UB		c[MN_CODE_MAX];
	ER		er;

	if ( !mn_mine(mid) ) return E_ID;
	if ( user_def(def, &d, &pd) < E_OK ) return E_MACV;
	er = user_code((CONST UB *)code, c);
	if ( er < E_OK ) return er;
	return mn_chg_atr(mid, pd, (CONST char *)c, atr);
}

/*
 * The labels of a list: n of them stride bytes apart, or (stride 0) one
 * after another each ending in its nought, as long as each is
 */
LOCAL ER svc_mn_set_lst( ID mid, CONST TS_UUID *def, CONST char *code,
			 CONST UB *labels, INT stride, INT n )
{
	TS_UUID		d;
	CONST TS_UUID	*pd;
	UB		c[MN_CODE_MAX], *l = NULL;
	SZ		size;
	INT		k;
	ER		er;

	if ( !mn_mine(mid) ) return E_ID;
	if ( n < 0 || stride < 0 ) return E_PAR;
	if ( user_def(def, &d, &pd) < E_OK ) return E_MACV;
	er = user_code((CONST UB *)code, c);
	if ( er < E_OK ) return er;
	if ( stride > 0 ) {
		if ( (SZ)stride * n > (SZ)0x7FFFFFFF ) return E_PAR;
		size = (SZ)stride * n;
		if ( n > 0 && !user_ok(labels, size, FALSE) ) return E_MACV;
		l = (UB *)Kmalloc(( size > 0 ) ? size : 1);
		if ( l == NULL ) return E_NOMEM;
		if ( n > 0 ) knl_ua_get(l, labels, size);
	} else {
		/* each label measured and copied in turn, into one block that grows */
		CONST UB *s = labels;
		SZ	at = 0, room = 0;

		for ( k = 0; k < n; k++ ) {
			UB	*one, *g;
			INT	len = user_str_all(s, FALSE, &one);

			if ( len < 0 ) {
				if ( l != NULL ) Kfree(l);
				return (ER)len;
			}
			if ( at + len + 1 > room ) {
				room = ( at + len + 1 ) * 2;
				g = (UB *)Kmalloc(room);
				if ( g == NULL ) {
					Kfree(one);
					if ( l != NULL ) Kfree(l);
					return E_NOMEM;
				}
				if ( l != NULL ) {
					knl_memcpy(g, l, at);
					Kfree(l);
				}
				l = g;
			}
			knl_memcpy(l + at, one, (SZ)len + 1);
			Kfree(one);
			at += (SZ)len + 1;
			s += len + 1;
		}
		if ( l == NULL ) {
			l = (UB *)Kmalloc(1);
			if ( l == NULL ) return E_NOMEM;
		}
	}
	er = mn_set_lst(mid, pd, (CONST char *)c, l, stride, n);
	Kfree(l);
	return er;
}

LOCAL ER svc_mn_chg_idx( ID mid, CONST TS_UUID *def, CONST char *code, INT index, UINT atr )
{
	TS_UUID		d;
	CONST TS_UUID	*pd;
	UB		c[MN_CODE_MAX];
	ER		er;

	if ( !mn_mine(mid) ) return E_ID;
	if ( user_def(def, &d, &pd) < E_OK ) return E_MACV;
	er = user_code((CONST UB *)code, c);
	if ( er < E_OK ) return er;
	return mn_chg_idx(mid, pd, (CONST char *)c, index, atr);
}

/* Shown on the process's window and waited for; what was chosen */
LOCAL ER svc_mn_pop_men( ID mid, ID wkey, INT x, INT y, UD when, T_MNSEL *sel )
{
	T_MNSEL	s;
	TS_UUID	u;
	INT	wid, pid, cmd;
	ER	er;

	if ( !mn_mine(mid) ) return E_ID;
	if ( !user_ok(sel, sizeof(*sel), TRUE) ) return E_MACV;
	er = knl_ob_key_uuid(wkey, OB_OP_WRITE, &u);
	if ( er < E_OK ) return er;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	mn_winlist_fill(mid);			/* ウインドウ, when the menu has it */
	mn_tail_fill(mid, wid);			/* 機能, 小物 and 実行 */
	pid = mn_opn_men(mid, wid, x, y);
	if ( pid < 0 ) return (ER)pid;
	wm_panel_draw(pid);
	wm_update();
	cmd = knl_wmobj_menu_run(pid, when);
	wm_panel_close(pid);
	wm_update();
	if ( cmd <= 0 ) {
		return ( cmd < 0 ) ? (ER)cmd : E_NOEXS;
	}
	er = mn_get_sel(mid, cmd, &s);
	if ( er >= E_OK && ( mn_winlist_do(&s) || mn_tail_do(&s, wid) ) ) {
		return E_NOEXS;			/* the system's: nothing for the program to do */
	}
	if ( er >= E_OK ) {
		knl_ua_put(sel, &s, sizeof(s));
	}
	return er;
}

/*
 * かな漢字変換 for a process: a session of the converter that is the
 * process's, keys given as the keyboard gives them and turned into the
 * converter's in the input mode each key came in. A session whose
 * process has ended is closed when the next is opened. The converter
 * learns for the person at the machine and offers what they learnt and
 * registered: a process of a session behind (knl_ses_at_front) is
 * answered E_BUSY until its session is the active one again, so that it
 * neither reads the candidates made from another person's learning nor
 * teaches it its own input (design 8.7.8).
 */
/*
 * As many sessions as the processes open: each made once and kept for the
 * next (its place does not move), in a table that doubles when it is
 * full, the one before left in place, so that kc_slot reads it without
 * the lock. Opening and closing are under kc_mtx.
 */
typedef struct {
	ID	owner;
	TS_UUID	prc;			/* the owner's process object: another process given the same number is not it */
	INT	kid;
	INT	roman;			/* how its letters were last typed: 1 romaji, 0 kana, -1 not yet */
} KCSLOT;

LOCAL KCSLOT	**volatile kc_tab = NULL;
LOCAL volatile INT kc_n = 0;
LOCAL INT	kc_cap = 0;
LOCAL ID	kc_mtx = 0;

LOCAL BOOL kc_lock( void )
{
	if ( kc_mtx == 0 ) {
		T_CMTX	c;
		ID	id;

		c.exinf = NULL;
		c.mtxatr = TA_INHERIT;
		c.ceilpri = 0;
		id = tk_cre_mtx(&c);
		if ( id <= 0 ) return FALSE;
		/* the first to set it wins; tasks on other processors race here */
		if ( atomic_cmpxchg((UW *)&kc_mtx, (UW)id, 0) == 0 ) {
			id = 0;
		}
		if ( id > 0 ) tk_del_mtx(id);
	}
	return (BOOL)( tk_loc_mtx(kc_mtx, TMO_FEVR) >= E_OK );
}

/* The caller's process object, zero for one made before there was a clock */
LOCAL void kc_prc_of( ID pid, TS_UUID *u )
{
	knl_memset(u, 0, sizeof(*u));
	if ( pid > 0 && knl_prc_uuid(pid, u, NULL) < E_OK ) {
		knl_memset(u, 0, sizeof(*u));
	}
}

LOCAL BOOL kc_same_prc( CONST TS_UUID *a, CONST TS_UUID *b )
{
	return (BOOL)( a->d.hi == b->d.hi && a->d.lo == b->d.lo );
}

LOCAL INT kc_slot( INT kid )
{
	INT	i, n = kc_n;
	KCSLOT	**t = kc_tab;
	ID	pid = ts_get_pid();
	TS_UUID	me;

	if ( kid <= 0 ) return -1;
	kc_prc_of(pid, &me);
	for ( i = 0; t != NULL && i < n; i++ ) {
		if ( t[i]->owner == pid && t[i]->kid == kid && kc_same_prc(&t[i]->prc, &me) ) return i;
	}
	return -1;
}

/* The caller converts only while its session is the active one, or it is the system's */
LOCAL ER kc_front( void )
{
	return knl_ses_at_front(ts_get_pid()) ? E_OK : E_BUSY;
}

/* A slot not in use, one more made when every one is: NULL without memory. Under kc_mtx. */
LOCAL KCSLOT *kc_free_slot( void )
{
	KCSLOT	**t = kc_tab, *e;
	T_RPRC	r;
	INT	i, cap = kc_cap;

	for ( i = 0; i < kc_n; i++ ) {
		TS_UUID	now;

		e = kc_tab[i];
		if ( e->owner > 0 ) kc_prc_of(e->owner, &now);
		if ( e->owner > 0 && ( ts_ref_prc(e->owner, &r) < E_OK || !kc_same_prc(&e->prc, &now) ) ) {
			kc_close(e->kid);		/* its process has gone, its number perhaps another's now */
			e->owner = 0;
		}
		if ( e->owner == 0 ) return e;
	}
	if ( kc_n >= kc_cap ) {
		cap = ( kc_cap > 0 ) ? kc_cap * 2 : 16;
		t = (KCSLOT **)Kcalloc((SZ)cap, sizeof(KCSLOT *));
		if ( t == NULL ) return NULL;
		for ( i = 0; i < kc_n; i++ ) t[i] = kc_tab[i];
	}
	e = (KCSLOT *)Kcalloc(1, sizeof(KCSLOT));
	if ( e == NULL ) {
		if ( t != kc_tab ) Kfree(t);
		return NULL;
	}
	t[kc_n] = e;
	kc_tab = t;
	kc_cap = cap;
	kc_n++;
	return e;
}

LOCAL INT svc_kc_open( void )
{
	KCSLOT	*e;
	INT	kid;

	if ( !kc_lock() ) return E_SYS;
	e = kc_free_slot();
	if ( e == NULL ) {
		tk_unl_mtx(kc_mtx);
		return E_NOMEM;
	}
	kid = kc_open();
	if ( kid <= 0 ) {
		tk_unl_mtx(kc_mtx);
		return ( kid < 0 ) ? kid : E_LIMIT;
	}
	e->kid = kid;
	e->roman = -1;
	kc_prc_of(ts_get_pid(), &e->prc);
	e->owner = ts_get_pid();
	tk_unl_mtx(kc_mtx);
	return kid;
}

/* Under kc_mtx, as opening is: a slot given back is not taken by an opening between the two */
LOCAL ER svc_kc_close( INT kid )
{
	INT	i;

	if ( !kc_lock() ) return E_SYS;
	i = kc_slot(kid);
	if ( i < 0 ) {
		tk_unl_mtx(kc_mtx);
		return E_ID;
	}
	kc_close(kid);
	kc_tab[i]->owner = 0;
	tk_unl_mtx(kc_mtx);
	return E_OK;
}

LOCAL UINT svc_kc_mode( void )
{
	return wm_msg_get_mode();
}

/* The composition, handed back to the process when the call has made it */
LOCAL INT kc_answer( INT r, CONST T_KCOUT *o, T_KCOUT *out )
{
	if ( r >= 0 && r != KC_NOTMINE ) {
		knl_ua_put(out, o, sizeof(T_KCOUT));
	}
	return r;
}

/*
 * A key as the keyboard gave it, in the input mode it came in (T_OBNTM
 * imode: the mode once the key was worked, in the keys' order). In 日本語
 * a key that is not a letter is the converter's while it is composing,
 * and a letter always: romaji as the letter, kana keys as the kana on
 * the key. In 英語 no key is the converter's. The mode is the caller's,
 * never the one the message line shows now: a mode key pressed after
 * this key may have changed that already.
 */
LOCAL INT svc_kc_hid_key( INT kid, UINT key, UINT mods, UINT mode, T_KCOUT *out )
{
	INT	i = kc_slot(kid), r, roman;
	UINT	code, stat = 0;
	BOOL	shift = (BOOL)( ( mods & ( HID_MOD_LSHIFT | HID_MOD_RSHIFT ) ) != 0 );
	UB	ch;
	T_KCOUT	*o;

	if ( i < 0 ) return E_ID;
	if ( kc_front() < E_OK ) return E_BUSY;
	if ( !user_ok(out, sizeof(*out), TRUE) ) return E_MACV;
	if ( ( mode & WM_MODE_ALPH ) != 0 ) {
		return KC_NOTMINE;
	}
	roman = ( ( mode & WM_MODE_ROMAN ) != 0 ) ? 1 : 0;
	if ( roman != kc_tab[i]->roman ) {
		(void)kc_input(kid, roman ? TSMOZC_M_ROMAN : 0);
		kc_tab[i]->roman = roman;
	}
	if ( shift ) stat |= TSMOZC_S_SHIFT;
	if ( ( mode & WM_MODE_KANA ) != 0 ) stat |= TSMOZC_S_KANA;
	code = kc_code_key(key, mods);
	if ( code == TSMOZC_K_PG_U || code == TSMOZC_K_PG_D ) {
		/* while candidates are listed the page keys turn the list's pages, as in a box of a panel */
		UB	*lb = (UB *)Kmalloc(256);
		INT	cnt = 0, first = 0, total = 0;

		if ( lb != NULL && kc_list(kid, lb, 256, &cnt, &first, &total) > 0 && cnt > 0 ) {
			code = ( code == TSMOZC_K_PG_U ) ? TSMOZC_K_LIST_PREV : TSMOZC_K_LIST_NEXT;
		}
		if ( lb != NULL ) Kfree(lb);
	}
	if ( code == 0 ) {
		ch = wm_key_char(key, mods);
		code = roman ? ( ( ch > 0x20 && ch < 0x7F ) ? ch : 0 ) : kc_kana_key_m(key, mods);
		if ( code == 0 ) return KC_NOTMINE;
	}
	o = (T_KCOUT *)Kmalloc(sizeof(T_KCOUT));
	if ( o == NULL ) return E_NOMEM;
	r = kc_answer(kc_key(kid, code, stat, o), o, out);
	Kfree(o);
	return r;
}

LOCAL INT svc_kc_choose( INT kid, INT n, T_KCOUT *out )
{
	T_KCOUT	*o;
	INT	r;

	if ( kc_slot(kid) < 0 ) return E_ID;
	if ( kc_front() < E_OK ) return E_BUSY;
	if ( !user_ok(out, sizeof(*out), TRUE) ) return E_MACV;
	o = (T_KCOUT *)Kmalloc(sizeof(T_KCOUT));
	if ( o == NULL ) return E_NOMEM;
	r = kc_answer(kc_choose(kid, n, o), o, out);
	Kfree(o);
	return r;
}

LOCAL INT svc_kc_list( INT kid, UB *buf, INT size, INT *p_count, INT *p_first, INT *p_total )
{
	UB	*b;
	INT	r, count = 0, first = 0, total = 0;

	if ( kc_slot(kid) < 0 ) return E_ID;
	if ( kc_front() < E_OK ) return E_BUSY;
	if ( size <= 0 || size > 65536 ) return E_PAR;
	if ( !user_ok(buf, size, TRUE) || !user_ok(p_count, sizeof(INT), TRUE)
	  || !user_ok(p_first, sizeof(INT), TRUE) || !user_ok(p_total, sizeof(INT), TRUE) ) return E_MACV;
	b = (UB *)Kmalloc(size);
	if ( b == NULL ) return E_NOMEM;
	r = kc_list(kid, b, size, &count, &first, &total);
	if ( r >= 0 ) {
		knl_ua_put(buf, b, size);
		knl_ua_put(p_count, &count, sizeof(count));
		knl_ua_put(p_first, &first, sizeof(first));
		knl_ua_put(p_total, &total, sizeof(total));
	}
	Kfree(b);
	return r;
}

/*
 * A message of a process on the system's message line (the band at the
 * foot of the screen): a line of UTF-8, taken into the kernel first, or
 * NULL to take the one there away. It stays until the next press or key.
 */
LOCAL ER svc_wm_msg_put( CONST UB *utf8 )
{
	UB	*line;
	INT	n;
	ER	er;

	if ( utf8 == NULL ) {
		return wm_msg_put(NULL);
	}
	/* the line as long as it is, to its nought or its line's end */
	n = user_str_all(utf8, TRUE, &line);
	if ( n < 0 ) {
		return (ER)n;
	}
	er = wm_msg_put((CONST char *)line);
	Kfree(line);
	return er;
}

/*
 * The look table: read by anyone, since everything drawn on the screen
 * shows it anyway. An entry ユーザ環境設定 sets (the pointer, the
 * keyboard, the sizes and times, the sound) is written by whoever may
 * write the user information it is kept in; the windows' look by
 * whoever may write the machine's settings; any other only by an
 * administrator, since it is what every window is drawn with.
 *
 * The table is the one of the screen, which shows the active session:
 * it is written from that session alone, and from the system's
 * (knl_ses_at_front; design 8.7.8). A person's setting written from a
 * session behind is theirs to keep in their ユーザ情報, which the program
 * writes: it is taken (wm_conf_apply) when their session is the active
 * one again, and E_OK is answered without the table changing. Anything
 * else from there is refused (E_BUSY).
 */
LOCAL UW svc_wm_look( UINT num )
{
	return wm_look(num);
}

/* Whether the credentials let ops on the system's object of role (fixed by default) */
LOCAL BOOL may_on( CONST char *role, CONST char *fixed, CONST T_OBCRD *crd, UINT ops );

LOCAL ER svc_wm_set_look( UINT num, UW value )
{
	CONST T_OBCRD	*crd = knl_ob_crd_of(ts_get_pid());
	BOOL		may;

	if ( cf_user_look(num) != NULL ) {
		may = may_on(SYSROLE_CONF_USER, SYSDEF_CONF_USER, crd, OB_OP_WRITE);
	} else if ( cf_look_look(num) != NULL ) {
		may = may_on(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, crd, OB_OP_WRITE);
	} else {
		may = knl_ob_is_admin(crd);
	}
	if ( !may ) {
		knl_ob_deny_note("wm_set_look", NULL, num, 0);
		return E_OACV;
	}
	if ( cf_user_look(num) != NULL ) {
		CONST CF_ITEM	*it = cf_user_look(num);

		if ( (INT)value < it->lo || (INT)value > it->hi ) {
			return E_PAR;
		}
		if ( !knl_ses_at_front(ts_get_pid()) ) {
			return E_OK;			/* kept in the person's ユーザ情報 only, taken when they are back */
		}
		return knl_look_setting(num, value);	/* a person's setting, not the scheme's */
	}
	if ( !knl_ses_at_front(ts_get_pid()) ) {
		return E_BUSY;
	}
	if ( cf_look_look(num) != NULL ) {
		/* the windows' look: on every window with a frame, at once */
		ER	er = knl_wm_look(num, (INT)value);

		if ( er > 0 ) {
			(void)wm_composite();
		}
		return ( er < E_OK ) ? er : E_OK;
	}
	return wm_set_look(num, value);
}

/* A key typed by a screen keyboard: its window, by a key that may write it */
/*
 * While the login gate is on (wm_login_gate) only the screen keyboard
 * started for the login, lock and first-user screens may type or set
 * where a finger presses: no other process reaches those screens.
 */
LOCAL BOOL login_gate_bars( void )
{
	ID	helper;

	if ( !wm_login_gated() ) {
		return FALSE;
	}
	helper = wm_login_helper();
	return (BOOL)( helper <= 0 || ts_get_pid() != helper );
}

/*
 * A key typed by a screen keyboard, or the places of a window where a
 * finger presses, go to a window of the caller's own session alone
 * (design 8.7.8 安全の境目, wm_ses_reach): a key that may write another
 * person's window -- one they were given, or an administrator's -- does
 * not reach into their session. A key goes in only while the caller's
 * session is the one on the screen.
 */
LOCAL ER svc_wm_key_put( ID key, UINT code, UINT mods )
{
	TS_UUID	u;
	INT	wid;
	ER	er;

	if ( login_gate_bars() ) return E_OACV;
	er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);
	if ( er < E_OK ) return er;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	er = wm_ses_reach(ts_get_pid(), wid, TRUE);
	if ( er < E_OK ) return er;
	return wm_obj_key_put(wid, code, mods);
}

/*
 * The places of a window where a finger presses at once, by a key that may
 * write it. The list is copied off the process's stack room: it is large.
 */
LOCAL ER svc_wm_press_area( ID key, CONST T_DPRECT *r, INT n )
{
	TS_UUID		u;
	T_DPRECT	*k = NULL;
	INT		wid;
	ER		er;

	if ( login_gate_bars() ) return E_OACV;
	er = knl_ob_key_uuid(key, OB_OP_WRITE, &u);
	if ( er < E_OK ) return er;
	if ( n < 0 || (SZ)n > (SZ)0x7FFFFFFF / (SZ)sizeof(T_DPRECT) ) return E_PAR;
	wid = wm_obj_wid(&u);
	if ( wid <= 0 ) return E_OBJ;
	er = wm_ses_reach(ts_get_pid(), wid, FALSE);
	if ( er < E_OK ) return er;
	if ( n > 0 ) {
		if ( !user_ok(r, (SZ)n * (SZ)sizeof(T_DPRECT), FALSE) ) return E_MACV;
		k = (T_DPRECT *)Kmalloc((SZ)n * (SZ)sizeof(T_DPRECT));
		if ( k == NULL ) return E_NOMEM;
		knl_ua_get(k, r, (SZ)n * (SZ)sizeof(T_DPRECT));
	}
	er = wm_obj_press_area(wid, k, n);
	if ( k != NULL ) Kfree(k);
	return er;
}

LOCAL ER svc_km_get( T_KMSTATE *st )
{
	T_KMSTATE	s;
	ER		er;

	if ( !user_ok(st, sizeof(*st), TRUE) ) {
		return E_MACV;
	}
	er = km_get(&s);
	if ( er >= E_OK ) {
		knl_ua_put(st, &s, sizeof(s));
	}
	return er;
}

/*
 * The layouts and the keys given others are the machine's settings: set
 * only by a process that may write them (SYSDEF_CONF_DEV), as システム
 * 環境設定 writes them, and asked here before anything is set.
 */
LOCAL ER svc_km_set( CONST T_KMSTATE *st, UINT what )
{
	T_KMSTATE	s;
	TS_UUID		u;
	ID		k;
	INT		n;

	if ( !user_ok(st, sizeof(*st), FALSE) ) {
		return E_MACV;
	}
	knl_ua_get(&s, st, sizeof(s));
	if ( ob_fnd_sys(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &u) < E_OK ) {
		return E_SYS;
	}
	/* whether the caller may write them: readers not kept out, a writer met waited for (up to a second) */
	for ( n = 0; ( k = ob_opn_obj(&u, OB_OP_WRITE | OB_O_WEXCL) ) == E_BUSY && n < 100; n++ ) {
		tk_dly_tsk(10);
	}
	if ( k < E_OK ) {
		return ( k == E_NOEXS ) ? E_NOEXS : E_OACV;
	}
	(void)ob_cls_obj(k);
	return km_set(&s, what);
}

LOCAL ER svc_km_getv( T_KMSTATEV *st )
{
	T_KMSTATEV	*s;
	ER		er;

	if ( !user_ok(st, sizeof(*st), TRUE) ) {
		return E_MACV;
	}
	s = (T_KMSTATEV *)Kmalloc(sizeof(*s));
	if ( s == NULL ) {
		return E_NOMEM;
	}
	er = km_getv(s);
	if ( er >= E_OK ) {
		knl_ua_put(st, s, sizeof(*s));
	}
	Kfree(s);
	return er;
}

/* The same as svc_km_set, for every key */
LOCAL ER svc_km_setv( CONST T_KMSTATEV *st, UINT what )
{
	T_KMSTATEV	*s;
	TS_UUID		u;
	ID		k;
	INT		n;
	ER		er;

	if ( !user_ok(st, sizeof(*st), FALSE) ) {
		return E_MACV;
	}
	if ( ob_fnd_sys(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, &u) < E_OK ) {
		return E_SYS;
	}
	for ( n = 0; ( k = ob_opn_obj(&u, OB_OP_WRITE | OB_O_WEXCL) ) == E_BUSY && n < 100; n++ ) {
		tk_dly_tsk(10);
	}
	if ( k < E_OK ) {
		return ( k == E_NOEXS ) ? E_NOEXS : E_OACV;
	}
	(void)ob_cls_obj(k);
	s = (T_KMSTATEV *)Kmalloc(sizeof(*s));
	if ( s == NULL ) {
		return E_NOMEM;
	}
	knl_ua_get(s, st, sizeof(*s));
	er = km_setv(s, what);
	Kfree(s);
	return er;
}

LOCAL INT svc_km_label( UINT what, UINT code, UINT mods, char *buf, INT max )
{
	char	s[64];
	INT	n;

	if ( max <= 0 || !user_ok(buf, (SZ)max, TRUE) ) {
		return E_MACV;
	}
	n = km_label(what, code, mods, s, ( max < (INT)sizeof(s) ) ? max : (INT)sizeof(s));
	if ( n >= 0 ) {
		knl_ua_put(buf, s, n + 1);
	}
	return n;
}

/* A rectangle of an environment the process may draw in, filled as the system fills with an entry of the look table */
LOCAL ER svc_wm_fill_look( INT gid, CONST T_DPRECT *r, UINT num )
{
	T_DPRECT	k;

	if ( !granted(gid) ) return E_ID;
	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	return wm_fill_look(gid, &k, num);
}

/* The size of the screen (a page's screen.width and height, among others) */
LOCAL ER svc_wm_screen( INT *p_w, INT *p_h )
{
	INT	w = 0, h = 0;

	if ( !user_ok(p_w, sizeof(*p_w), TRUE) || !user_ok(p_h, sizeof(*p_h), TRUE) ) {
		return E_MACV;
	}
	wm_screen_main(&w, &h);		/* programs centre and keep what they open on it */
	knl_ua_put(p_w, &w, sizeof(w));
	knl_ua_put(p_h, &h, sizeof(h));
	return E_OK;
}

/* The main screen's rectangle in the view: where wm_screen's size stands, not at the corner when a screen is left of it or above it */
LOCAL ER svc_wm_screen_main( T_DPRECT *r )
{
	T_DPRECT	m;

	if ( !user_ok(r, sizeof(*r), TRUE) ) {
		return E_MACV;
	}
	wm_screen_main_rect(&m);
	knl_ua_put(r, &m, sizeof(m));
	return E_OK;
}

/* The screen a window with no place kept opens on: the pointer's, else the main one */
LOCAL ER svc_wm_screen_new( T_DPRECT *r )
{
	T_DPRECT	m;

	if ( !user_ok(r, sizeof(*r), TRUE) ) {
		return E_MACV;
	}
	wm_screen_new_rect(&m);
	knl_ua_put(r, &m, sizeof(m));
	return E_OK;
}

/* The screen a point of the view is on, the main one when it is on none */
LOCAL ER svc_wm_screen_of( INT x, INT y, T_DPRECT *r )
{
	T_DPRECT	m;

	if ( !user_ok(r, sizeof(*r), TRUE) ) {
		return E_MACV;
	}
	wm_screen_of(x, y, &m);
	knl_ua_put(r, &m, sizeof(m));
	return E_OK;
}

/* A rectangle of the view as a place to keep (its screen, and from that screen's corner) */
LOCAL ER svc_wm_place_keep( CONST T_DPRECT *view, T_WMPLACE *p )
{
	T_DPRECT	v;
	T_WMPLACE	k;
	ER		er;

	if ( user_rect(view, &v) < E_OK || !user_ok(p, sizeof(*p), TRUE) ) {
		return E_MACV;
	}
	er = wm_place_keep(&v, &k);
	if ( er >= E_OK ) knl_ua_put(p, &k, sizeof(k));
	return er;
}

/* A kept place back into the view: 1 on its screen, 0 on the main screen in place of one not there */
LOCAL ER svc_wm_place_open( CONST T_WMPLACE *p, T_DPRECT *view )
{
	T_WMPLACE	k;
	T_DPRECT	v;
	ER		er;

	if ( !user_ok(p, sizeof(*p), FALSE) || !user_ok(view, sizeof(*view), TRUE) ) {
		return E_MACV;
	}
	knl_ua_get(&k, p, sizeof(k));
	er = wm_place_open(&k, &v);
	if ( er >= E_OK ) knl_ua_put(view, &v, sizeof(v));
	return er;
}

/* How much farther a handle is reached by the press made at when: a number, nothing to copy */
LOCAL INT svc_wm_hit_slop( UD when )
{
	return wm_hit_slop(when);
}

/*
 * A rectangle of the screen copied into the process's memory (a program
 * that shares the screen the person chose to share, as the browser's
 * getDisplayMedia does), 'pitch' pixels to a row. The rows pass through
 * a band of the kernel's memory, GRAB_BAND pixels at most, each band
 * copied under the manager's lock as wm_grab_screen copies it.
 */
#define GRAB_BAND	( 64 * 1024 )

LOCAL ER svc_wm_grab_screen( UW *dst, INT pitch, CONST T_DPRECT *r, BOOL pointer )
{
	T_DPRECT	k, band;
	UW		*buf;
	INT		w, h, y, i, rows;
	ER		er = E_OK;

	if ( user_rect(r, &k) < E_OK ) return E_MACV;
	w = k.right - k.left;
	h = k.bottom - k.top;
	if ( w <= 0 || h <= 0 || pitch < w ) return E_PAR;
	if ( !user_ok(dst, ( (SZ)( h - 1 ) * pitch + w ) * (SZ)sizeof(UW), TRUE) ) return E_MACV;
	/* only while the caller's session is on the screen: never another person's, nor the login's (wm_ses_screen) */
	er = wm_ses_screen(ts_get_pid());
	if ( er < E_OK ) return er;
	rows = GRAB_BAND / w;
	if ( rows < 1 ) rows = 1;
	if ( rows > h ) rows = h;
	buf = (UW *)Kmalloc((size_t)rows * (size_t)w * sizeof(UW));
	if ( buf == NULL ) return E_NOMEM;
	for ( y = 0; y < h && er >= E_OK; y += rows ) {
		band = k;
		band.top = k.top + y;
		band.bottom = ( band.top + rows < k.bottom ) ? band.top + rows : k.bottom;
		er = wm_grab_screen(buf, w, &band, pointer);
		for ( i = 0; er >= E_OK && i < band.bottom - band.top; i++ ) {
			knl_ua_put(dst + (SZ)( y + i ) * pitch, buf + (SZ)i * w, (SZ)w * (SZ)sizeof(UW));
		}
	}
	Kfree(buf);
	return er;
}

/* The windows that can be shared, into the process's memory */
LOCAL INT svc_wm_share_list( T_WMSHARE *v, INT max )
{
	T_WMSHARE	*k;
	INT		cap = knl_wm_nwin(), n;

	if ( max <= 0 ) return 0;
	if ( max > cap ) max = cap;
	if ( !user_ok(v, (SZ)max * (SZ)sizeof(*v), TRUE) ) return E_MACV;
	k = (T_WMSHARE *)Kmalloc((size_t)max * sizeof(*k));
	if ( k == NULL ) return E_NOMEM;
	n = wm_share_list(k, max);
	if ( n > 0 ) knl_ua_put(v, k, (SZ)n * (SZ)sizeof(*k));
	Kfree(k);
	return n;
}

/*
 * A window's work area copied into the process's memory, through a band
 * of the kernel's memory as a rectangle of the screen is. The window can
 * change size between two bands; what was copied is then no one picture,
 * and E_BUSY says to take the next.
 */
LOCAL ER svc_wm_grab_window( T_WMGRAB *ug )
{
	T_WMGRAB	g;
	UW		*buf;
	INT		rows, y, i, w = 0, h = 0, ww = 0, wh = 0, cw, ch;
	ER		er = E_OK;

	if ( !user_ok(ug, sizeof(*ug), TRUE) ) return E_MACV;
	knl_ua_get(&g, ug, sizeof(g));
	if ( g.maxw <= 0 || g.maxh <= 0 || g.pitch < g.maxw ) return E_PAR;
	/*
	 * a window of the caller's session alone, while that session is on
	 * the screen (wm_ses_reach), and none while the screens of the login
	 * and the lock are up (wm_ses_screen): what is typed there is shown
	 */
	if ( ts_get_pid() > 0 && wm_login_gated() ) return E_OACV;
	er = wm_ses_reach(ts_get_pid(), g.wid, TRUE);
	if ( er == E_ID ) return E_NOEXS;
	if ( er < E_OK ) return er;
	if ( !user_ok(g.dst, ( (SZ)( g.maxh - 1 ) * g.pitch + g.maxw ) * (SZ)sizeof(UW), TRUE) ) return E_MACV;
	rows = GRAB_BAND / g.maxw;
	if ( rows < 1 ) rows = 1;
	if ( rows > g.maxh ) rows = g.maxh;
	buf = (UW *)Kmalloc((size_t)rows * (size_t)g.maxw * sizeof(UW));
	if ( buf == NULL ) return E_NOMEM;
	er = wm_grab_rows(g.wid, g.serial, buf, g.maxw, 0, rows, g.maxw, &ww, &wh);
	cw = ( ww < g.maxw ) ? ww : g.maxw;
	ch = ( wh < g.maxh ) ? wh : g.maxh;
	for ( y = 0; er >= E_OK && y < ch; y += rows ) {
		if ( y > 0 ) {
			er = wm_grab_rows(g.wid, g.serial, buf, g.maxw, y, rows, g.maxw, &w, &h);
			if ( er >= E_OK && ( w != ww || h != wh ) ) er = E_BUSY;
		}
		for ( i = 0; er >= E_OK && i < rows && y + i < ch; i++ ) {
			knl_ua_put(g.dst + (SZ)( y + i ) * g.pitch, buf + (SZ)i * g.maxw, (SZ)cw * (SZ)sizeof(UW));
		}
	}
	Kfree(buf);
	if ( er < E_OK ) return er;
	g.w = cw;
	g.h = ch;
	knl_ua_put(ug, &g, sizeof(g));
	return E_OK;
}

/* A scroll bar as the windows' own are drawn, in a window of the process's */
LOCAL ER svc_wm_draw_bar( INT gid, CONST T_DPRECT *r, CONST T_WMBAR *b, BOOL across, BOOL active )
{
	T_DPRECT	k;
	T_WMBAR		kb;

	if ( !granted(gid) ) return E_ID;
	if ( user_rect(r, &k) < E_OK || !user_ok(b, sizeof(*b), FALSE) ) return E_MACV;
	knl_ua_get(&kb, b, sizeof(kb));
	return wm_draw_bar(gid, &k, &kb, across, active);
}

/*
 * The tray for a process (design 18.16). The tray is an object of the
 * system's, kept open with a key of the kernel's, and a key answers
 * only the one that opened it; so a process's call is done by a task
 * of the kernel's, one call at a time, and what goes in and comes out
 * passes through memory of the kernel's. What a process puts in and
 * takes out is the person's, as the desktop's windows' is. The task
 * works for the caller's session (knl_ses_work), so that the call uses
 * that session's tray.
 */
#define TJ_PSH		1
#define TJ_ADD		2
#define TJ_SET		3
#define TJ_STS		4
#define TJ_REF		5
#define TJ_REA		6
#define TJ_SEL		7
#define TJ_MOV		8
#define TJ_DEL		9
#define TJ_CLR		10
#define TJ_STSV		11
#define TJ_BYTES_MAX	( 16 * 1024 * 1024 )	/* bytes of one set going in or one record coming out */
#define TJ_PRI		12

typedef struct {
	INT	op;
	INT	level, rec, to, n;
	T_TRREC	*r;			/* n of them, each one's bytes copied in */
	UB	*name;			/* the set's name, whole, or NULL */
	UB	*buf;
	SZ	size, asz;
	T_TRSTS	sts;
	T_TRINF	inf;
	ID	sid;			/* the caller's session, whose tray the task uses */
	ER	er;
} TRJOB;

LOCAL ID	tj_mtx = 0;		/* one call at a time */
LOCAL ID	tj_go = 0, tj_done = 0;
LOCAL ID	tj_tsk = 0;
LOCAL TRJOB	tj;

LOCAL void tj_task( INT stacd, void *exinf )
{
	(void)stacd;
	(void)exinf;
	for ( ;; ) {
		if ( tk_wai_sem(tj_go, 1, TMO_FEVR) < E_OK ) {
			continue;
		}
		if ( tj.sid < 0 ) {
			tj.er = (ER)tj.sid;		/* a process with no session has no tray */
			(void)tk_sig_sem(tj_done, 1);
			continue;
		}
		(void)knl_ses_work(tj.sid);
		switch ( tj.op ) {
		case TJ_PSH:	tj.er = tr_psh_dat(tj.r, tj.n, tj.name);			break;
		case TJ_ADD:	tj.er = tr_add_dat(tj.r, tj.n);				break;
		case TJ_SET:	tj.er = tr_set_dat(( tj.n > 0 ) ? tj.r : NULL, tj.n);		break;
		case TJ_STS:	tj.er = tr_get_sts(&tj.sts);					break;
		case TJ_STSV:	tj.er = tr_get_stsv((T_TRSTSV *)tj.buf, tj.size);		break;
		case TJ_REF:	tj.er = tr_ref_rec(tj.level, tj.rec, &tj.inf);			break;
		case TJ_REA:	tj.er = tr_rea_rec(tj.level, tj.rec, tj.buf, tj.size, &tj.asz);	break;
		case TJ_SEL:	tj.er = tr_sel_dat(tj.level);					break;
		case TJ_MOV:	tj.er = tr_mov_dat(tj.level, tj.to);				break;
		case TJ_DEL:	tj.er = tr_del_dat(tj.level);					break;
		case TJ_CLR:	tj.er = tr_clr_tra();						break;
		default:	tj.er = E_PAR;							break;
		}
		(void)tk_sig_sem(tj_done, 1);
	}
}

/* The task and what it waits on, made the first time a process asks; the lock taken */
LOCAL ER tj_begin( void )
{
	if ( tj_mtx == 0 ) {
		T_CMTX	c;
		ID	id;

		c.exinf = NULL;
		c.mtxatr = TA_INHERIT;
		c.ceilpri = 0;
		id = tk_cre_mtx(&c);
		if ( id <= 0 ) return E_NOMEM;
		/* the first to set it wins; tasks on other processors race here */
		if ( atomic_cmpxchg((UW *)&tj_mtx, (UW)id, 0) == 0 ) {
			id = 0;
		}
		if ( id > 0 ) tk_del_mtx(id);
	}
	if ( tk_loc_mtx(tj_mtx, TMO_FEVR) < E_OK ) return E_SYS;
	if ( tj_tsk <= 0 ) {
		T_CSEM	cs;
		T_CTSK	ct;

		knl_memset(&cs, 0, sizeof(cs));
		cs.sematr = TA_TFIFO | TA_FIRST;
		cs.maxsem = 1;
		if ( tj_go <= 0 ) tj_go = tk_cre_sem(&cs);
		if ( tj_done <= 0 ) tj_done = tk_cre_sem(&cs);
		knl_memset(&ct, 0, sizeof(ct));
		ct.tskatr = TA_HLNG | TA_RNG0;
		ct.task = (FP)tj_task;
		ct.itskpri = TJ_PRI;
		ct.stksz = 16 * 1024;
		if ( tj_go > 0 && tj_done > 0 ) {
			tj_tsk = tk_cre_tsk(&ct);
			if ( tj_tsk > 0 && tk_sta_tsk(tj_tsk, 0) < E_OK ) {
				(void)tk_del_tsk(tj_tsk);
				tj_tsk = 0;
			}
		}
		if ( tj_tsk <= 0 ) {
			tj_tsk = 0;
			(void)tk_unl_mtx(tj_mtx);
			return E_NOMEM;
		}
	}
	knl_memset(&tj, 0, sizeof(tj));
	return E_OK;
}

/* The call done by the task; its answer, the lock still held */
LOCAL ER tj_run( INT op )
{
	tj.op = op;
	tj.sid = knl_ses_of(ts_get_pid());
	(void)tk_sig_sem(tj_go, 1);
	(void)tk_wai_sem(tj_done, 1, TMO_FEVR);
	return tj.er;
}

LOCAL void tj_end( void )
{
	INT	i;

	for ( i = 0; tj.r != NULL && i < tj.n; i++ ) {
		if ( tj.r[i].data != NULL ) Kfree((void *)tj.r[i].data);
	}
	if ( tj.r != NULL ) Kfree(tj.r);
	if ( tj.name != NULL ) Kfree(tj.name);
	if ( tj.buf != NULL ) Kfree(tj.buf);
	tj.r = NULL;
	tj.name = NULL;
	tj.buf = NULL;
	tj.n = 0;
	(void)tk_unl_mtx(tj_mtx);
}

/* The tray records of a process's set, each one's bytes copied in */
LOCAL ER tj_recs( CONST T_TRREC *recs, INT n )
{
	SZ	total = 0;
	INT	i;

	if ( n <= 0 || (SZ)n > TJ_BYTES_MAX / (SZ)sizeof(T_TRREC) ) return E_PAR;
	if ( !user_ok(recs, sizeof(T_TRREC) * (SZ)n, FALSE) ) return E_MACV;
	tj.r = (T_TRREC *)Kmalloc(sizeof(T_TRREC) * (SZ)n);
	if ( tj.r == NULL ) return E_NOMEM;
	for ( i = 0; i < n; i++ ) {
		T_TRREC	r;

		knl_ua_get(&r, &recs[i], sizeof(r));

		tj.r[i] = r;
		tj.r[i].data = NULL;
		tj.n = i + 1;
		if ( r.size < 0 || r.size > TJ_BYTES_MAX - total ) return E_LIMIT;
		total += r.size;
		if ( r.size > 0 ) {
			if ( !user_ok(r.data, r.size, FALSE) ) return E_MACV;
			tj.r[i].data = Kmalloc(r.size);
			if ( tj.r[i].data == NULL ) return E_NOMEM;
			knl_ua_get((void *)tj.r[i].data, r.data, r.size);
		}
	}
	return E_OK;
}

LOCAL ER svc_tr_put( INT op, CONST T_TRREC *recs, INT n, CONST UB *name )
{
	ER	er = tj_begin();

	if ( er < E_OK ) return er;
	if ( op == TJ_SET && n == 0 ) {
		er = E_OK;
	} else {
		er = tj_recs(recs, n);
	}
	if ( er >= E_OK && name != NULL ) {
		INT	k = user_str_all(name, FALSE, &tj.name);

		if ( k < 0 ) er = (ER)k;
	}
	if ( er >= E_OK ) er = tj_run(op);
	tj_end();
	return er;
}

LOCAL ER svc_tr_psh_dat( CONST T_TRREC *recs, INT n, CONST UB *name )
{
	return svc_tr_put(TJ_PSH, recs, n, name);
}

LOCAL ER svc_tr_add_dat( CONST T_TRREC *recs, INT n )
{
	return svc_tr_put(TJ_ADD, recs, n, NULL);
}

LOCAL ER svc_tr_set_dat( CONST T_TRREC *recs, INT n )
{
	return svc_tr_put(TJ_SET, recs, n, NULL);
}

LOCAL ER svc_tr_get_sts( T_TRSTS *sts )
{
	ER	er;

	if ( !user_ok(sts, sizeof(*sts), TRUE) ) return E_MACV;
	if ( ( er = tj_begin() ) < E_OK ) return er;
	er = tj_run(TJ_STS);
	if ( er >= E_OK ) knl_ua_put(sts, &tj.sts, sizeof(tj.sts));
	tj_end();
	return er;
}

/* The tray whole: the bytes it takes, copied out when they fit in size (tray.h) */
LOCAL ER svc_tr_get_stsv( T_TRSTSV *sts, SZ size )
{
	ER	er;

	if ( size < 0 || ( size > 0 && ( sts == NULL || !user_ok(sts, size, TRUE) ) ) ) return E_MACV;
	if ( size > TJ_BYTES_MAX ) size = TJ_BYTES_MAX;
	if ( ( er = tj_begin() ) < E_OK ) return er;
	if ( size > 0 ) {
		tj.buf = (UB *)Kmalloc(size);
		tj.size = ( tj.buf != NULL ) ? size : 0;
	}
	er = ( size > 0 && tj.buf == NULL ) ? E_NOMEM : tj_run(TJ_STSV);
	/* the whole when it fitted, else the head alone when there was room for it */
	if ( er >= E_OK && tj.buf != NULL && size >= TR_STSV_HEAD ) {
		knl_ua_put(sts, tj.buf, ( (SZ)er <= size ) ? (SZ)er : TR_STSV_HEAD);
	}
	tj_end();
	return er;
}

LOCAL ER svc_tr_ref_rec( INT level, INT rec, T_TRINF *inf )
{
	ER	er;

	if ( !user_ok(inf, sizeof(*inf), TRUE) ) return E_MACV;
	if ( ( er = tj_begin() ) < E_OK ) return er;
	tj.level = level;
	tj.rec = rec;
	er = tj_run(TJ_REF);
	if ( er >= E_OK ) knl_ua_put(inf, &tj.inf, sizeof(tj.inf));
	tj_end();
	return er;
}

LOCAL ER svc_tr_rea_rec( INT level, INT rec, void *buf, SZ size, SZ *p_asize )
{
	ER	er;

	if ( size < 0 || ( buf != NULL && size > 0 && !user_ok(buf, size, TRUE) )
	  || ( p_asize != NULL && !user_ok(p_asize, sizeof(*p_asize), TRUE) ) ) {
		return E_MACV;
	}
	if ( size > TJ_BYTES_MAX ) size = TJ_BYTES_MAX;
	if ( ( er = tj_begin() ) < E_OK ) return er;
	tj.level = level;
	tj.rec = rec;
	if ( buf != NULL && size > 0 ) {
		tj.buf = (UB *)Kmalloc(size);
		tj.size = ( tj.buf != NULL ) ? size : 0;
	}
	er = ( buf != NULL && size > 0 && tj.buf == NULL ) ? E_NOMEM : tj_run(TJ_REA);
	if ( er >= E_OK ) {
		if ( tj.buf != NULL ) {
			knl_ua_put(buf, tj.buf, ( tj.asz < size ) ? tj.asz : size);
		}
		if ( p_asize != NULL ) knl_ua_put(p_asize, &tj.asz, sizeof(tj.asz));
	}
	tj_end();
	return er;
}

LOCAL ER svc_tr_one( INT op, INT level, INT to )
{
	ER	er = tj_begin();

	if ( er < E_OK ) return er;
	tj.level = level;
	tj.to = to;
	er = tj_run(op);
	tj_end();
	return er;
}

LOCAL ER svc_tr_sel_dat( INT level )		{ return svc_tr_one(TJ_SEL, level, 0); }
LOCAL ER svc_tr_mov_dat( INT level, INT to )	{ return svc_tr_one(TJ_MOV, level, to); }
LOCAL ER svc_tr_del_dat( INT level )		{ return svc_tr_one(TJ_DEL, level, 0); }
LOCAL ER svc_tr_clr_tra( void )			{ return svc_tr_one(TJ_CLR, 0, 0); }

LOCAL const FP wm_svc_tbl[TSN_WM_MAX + 1] = {
	[TSN_NUMBER(TSN_WM_OBJ_GID)]	= F(svc_wm_obj_gid),
	[TSN_NUMBER(TSN_WM_OBJ_FLUSH)]	= F(svc_wm_obj_flush),
	[TSN_NUMBER(TSN_WM_KEY_CHAR)]	= F(svc_wm_key_char),
	[TSN_NUMBER(TSN_MN_CRE_MEN)]	= F(svc_mn_cre_men),
	[TSN_NUMBER(TSN_MN_DEL_MEN)]	= F(svc_mn_del_men),
	[TSN_NUMBER(TSN_MN_CHG_ATR)]	= F(svc_mn_chg_atr),
	[TSN_NUMBER(TSN_MN_SET_LST)]	= F(svc_mn_set_lst),
	[TSN_NUMBER(TSN_MN_CHG_IDX)]	= F(svc_mn_chg_idx),
	[TSN_NUMBER(TSN_MN_POP_MEN)]	= F(svc_mn_pop_men),
	[TSN_NUMBER(TSN_KC_OPEN)]	= F(svc_kc_open),
	[TSN_NUMBER(TSN_KC_CLOSE)]	= F(svc_kc_close),
	[TSN_NUMBER(TSN_KC_HID_KEY)]	= F(svc_kc_hid_key),
	[TSN_NUMBER(TSN_KC_CHOOSE)]	= F(svc_kc_choose),
	[TSN_NUMBER(TSN_KC_LIST)]	= F(svc_kc_list),
	[TSN_NUMBER(TSN_KC_MODE)]	= F(svc_kc_mode),
	[TSN_NUMBER(TSN_WM_MSG_PUT)]	= F(svc_wm_msg_put),
	[TSN_NUMBER(TSN_WM_LOOK)]	= F(svc_wm_look),
	[TSN_NUMBER(TSN_WM_SET_LOOK)]	= F(svc_wm_set_look),
	[TSN_NUMBER(TSN_WM_DRAW_BAR)]	= F(svc_wm_draw_bar),
	[TSN_NUMBER(TSN_TR_PSH_DAT)]	= F(svc_tr_psh_dat),
	[TSN_NUMBER(TSN_TR_ADD_DAT)]	= F(svc_tr_add_dat),
	[TSN_NUMBER(TSN_TR_SET_DAT)]	= F(svc_tr_set_dat),
	[TSN_NUMBER(TSN_TR_GET_STS)]	= F(svc_tr_get_sts),
	[TSN_NUMBER(TSN_TR_REF_REC)]	= F(svc_tr_ref_rec),
	[TSN_NUMBER(TSN_TR_REA_REC)]	= F(svc_tr_rea_rec),
	[TSN_NUMBER(TSN_TR_SEL_DAT)]	= F(svc_tr_sel_dat),
	[TSN_NUMBER(TSN_TR_MOV_DAT)]	= F(svc_tr_mov_dat),
	[TSN_NUMBER(TSN_TR_DEL_DAT)]	= F(svc_tr_del_dat),
	[TSN_NUMBER(TSN_TR_CLR_TRA)]	= F(svc_tr_clr_tra),
	[TSN_NUMBER(TSN_WM_OBJ_SURF)]	= F(svc_wm_obj_surf),
	[TSN_NUMBER(TSN_WM_OBJ_PUT)]	= F(svc_wm_obj_put),
	[TSN_NUMBER(TSN_WM_KEY_PUT)]	= F(svc_wm_key_put),
	[TSN_NUMBER(TSN_KM_GET)]	= F(svc_km_get),
	[TSN_NUMBER(TSN_KM_SET)]	= F(svc_km_set),
	[TSN_NUMBER(TSN_KM_LABEL)]	= F(svc_km_label),
	[TSN_NUMBER(TSN_WM_SCREEN)]	= F(svc_wm_screen),
	[TSN_NUMBER(TSN_WM_HIT_SLOP)]	= F(svc_wm_hit_slop),
	[TSN_NUMBER(TSN_WM_GRAB_SCREEN)]	= F(svc_wm_grab_screen),
	[TSN_NUMBER(TSN_WM_SHARE_LIST)]		= F(svc_wm_share_list),
	[TSN_NUMBER(TSN_WM_GRAB_WINDOW)]	= F(svc_wm_grab_window),
	[TSN_NUMBER(TSN_WM_PRESS_AREA)]		= F(svc_wm_press_area),
	[TSN_NUMBER(TSN_WM_FILL_LOOK)]		= F(svc_wm_fill_look),
	[TSN_NUMBER(TSN_WM_SCREEN_MAIN)]	= F(svc_wm_screen_main),
	[TSN_NUMBER(TSN_WM_PLACE_KEEP)]		= F(svc_wm_place_keep),
	[TSN_NUMBER(TSN_WM_PLACE_OPEN)]		= F(svc_wm_place_open),
	[TSN_NUMBER(TSN_WM_SCREEN_NEW)]		= F(svc_wm_screen_new),
	[TSN_NUMBER(TSN_WM_SCREEN_OF)]		= F(svc_wm_screen_of),
	[TSN_NUMBER(TSN_KM_GETV)]	= F(svc_km_getv),
	[TSN_NUMBER(TSN_KM_SETV)]	= F(svc_km_setv),
	[TSN_NUMBER(TSN_TR_GET_STSV)]	= F(svc_tr_get_stsv),
	[TSN_NUMBER(TSN_WM_PANEL_CLONE)]	= F(svc_wm_panel_clone),
	[TSN_NUMBER(TSN_WM_IDLE_HOLD)]	= F(wm_idle_hold),
};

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

/* tk_ (class 0) for a task of a process: svc_tk.c */
IMPORT const FP knl_tk_prc_tbl[TSN_TK_MAX + 1];
/* gp_ (class 10), the GPU: device/gpu/gpu_svc.c */
IMPORT const FP knl_gp_svc_tbl[TSN_GP_MAX + 1];
/* sr_ (class 11), the serial ports: device/ser/ser_svc.c */
IMPORT const FP knl_sr_svc_tbl[TSN_SR_MAX + 1];
/* us_ (class 12), USB devices of a program's own: device/usb/uusb.c */
IMPORT const FP knl_us_svc_tbl[TSN_US_MAX + 1];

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
LOCAL BOOL may_on( CONST char *role, CONST char *fixed, CONST T_OBCRD *crd, UINT ops )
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
		ok = may_on(SYSROLE_CALENDAR, SYSDEF_CALENDAR, crd, OB_OP_ATRRD | OB_OP_ATRWR);
		break;
	  case TSN_RIGHT_CONF_DEV:
		ok = may_on(SYSROLE_CONF_DEV, SYSDEF_CONF_DEV, crd, OB_OP_WRITE);
		break;
	  case TSN_RIGHT_CONF_USER:
		ok = may_on(SYSROLE_CONF_USER, SYSDEF_CONF_USER, crd, OB_OP_WRITE);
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
		fn = ts_svc_tbl[no];
	} else if ( cls == TSN_CLASS_DT && no <= TSN_DT_MAX ) {
		fn = ( prc > 0 ) ? dt_prc_tbl[no] : dt_svc_tbl[no];
	} else if ( cls == TSN_CLASS_TM && no <= TSN_TM_MAX ) {
		fn = ( prc > 0 ) ? tm_prc_tbl[no] : tm_svc_tbl[no];
	} else if ( cls == TSN_CLASS_OB && no <= TSN_OB_MAX ) {
		fn = knl_ob_svc_tbl[no];
	} else if ( cls == TSN_CLASS_FS && no <= TSN_FS_MAX ) {
		fn = fs_svc_tbl[no];
	} else if ( cls == TSN_CLASS_SO && no <= TSN_SO_MAX ) {
		fn = knl_so_svc_tbl[no];
	} else if ( cls == TSN_CLASS_DP && no <= TSN_DP_MAX ) {
		fn = dp_svc_tbl[no];
	} else if ( cls == TSN_CLASS_WM && no <= TSN_WM_MAX ) {
		fn = wm_svc_tbl[no];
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
