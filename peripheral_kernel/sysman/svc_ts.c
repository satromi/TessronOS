/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	svc_ts.c
 *	The process calls (ts_, class 1) as a process makes them: what it
 *	hands by pointer is made sure of (user_ok) and copied through the
 *	kernel's own memory, and what it does to another process takes the
 *	right to that process's object. Called by the gateway (svc_gate.c).
 */

#include <sys/machine.h>
#include "kernel.h"
#include <ts/svc.h>
#include <ts/time.h>
#include <ts/proc.h>
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/umem.h>
#include <ts/psx.h>
#include <ts/sbx.h>
#include "obj/obj.h"
#include "sysman.h"
#include "sysdepend/cpu/cpu_ext.h"
#include "svc_gate.h"
#include "svc_int.h"

#define F(fn)	((FP)(fn))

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
	er = knl_svc_cstr(path, p, FS_PATH_MAX);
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
	er = knl_svc_cstr(path, p, FS_PATH_MAX);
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

LOCAL ER svc_ts_set_sbx( UINT groups, UINT how )
{
	return knl_prc_set_sbx(groups, how);
}

LOCAL INT svc_ts_get_sbx( void )
{
	return (INT)knl_prc_sbx();
}

EXPORT const FP knl_ts_svc_tbl[TSN_TS_MAX + 1] = {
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
