/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wifi_user_rpi5.c (Raspberry Pi 5, Raspberry Pi 4)
 *	The hypercalls of the Wi-Fi's SDIO host inside the rump kernel
 *	(rumpcomp/wifi/tswifi_sdio.c, design 9.6.8) that wait or need the
 *	system above the host, whose registers, interrupt and memory are
 *	device/net/wifi/wifi_sdio.c's:
 *
 *	- the looking for the host and the waiting for its interrupt, with
 *	  the rump kernel's virtual processor let go meanwhile;
 *	- the files bwfm asks for by name: the firmware and the regulatory
 *	  data from their objects (record 1), and the board's settings read
 *	  out of their document (record 0, wifi_nvram.c). The Pi 400 and some
 *	  Compute Modules have the CYW43456, whose firmware the system does
 *	  not include: such a machine has no Wi-Fi (knl_wifi5_no_firmware).
 *
 *	The Wi-Fi manager (network/wifi/wifi.c) starts the chip once the
 *	object layer is up, and is given the frames the chip receives.
 */

#include <sys/machine.h>

#if defined(USE_WIFI) && !defined(X64)

#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/dlog.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include "network/so_int.h"
#include "network/wifi/wifi_ext.h"
#include "tstdlib.h"
#include "rumpglue.h"
#include "wifi_user.h"

/*
 * The rump kernel's virtual processor is let go while these wait; with
 * OpenBSD's layer they are called from outside the rump kernel
 */
#ifdef WIFI_OBSD
#define W_UNSCHED(n)	( (void)(n) )
#define W_SCHED(n)	( (void)(n) )
#else
#define W_UNSCHED(n)	knl_rump_unsched(&n)
#define W_SCHED(n)	knl_rump_sched(n)
#endif

/* NetBSD's errno values the hypercalls answer with */
#define NB_ENOENT	2
#define NB_ENXIO	6
#define NB_ENOMEM	12
#define NB_EINVAL	22

/* The files bwfm asks for, and the object each comes from */
#define W5_FW_BIN	0
#define W5_FW_NVRAM	1

typedef struct {
	CONST char	*name;
	CONST char	*uuid;
	INT		kind;
} W5_FW;

LOCAL CONST W5_FW	w5_fw[] = {
	{ "brcmfmac43455-sdio.bin",		SYSDEF_FW_BWFM43455,	 W5_FW_BIN },
	{ "brcmfmac43455-sdio.clm_blob",	SYSDEF_FW_BWFM43455_CLM, W5_FW_BIN },
	{ "brcmfmac43455-sdio.txt",		SYSDEF_FW_BWFM43455_NV,	 W5_FW_NVRAM },
};

LOCAL BOOL	w5_no_fw = FALSE;	/* the driver asked for a chip's files the system does not have */

/* ---------------------------------------------------------------- the host */

/* Whether there is a host, and where; 0, or ENXIO when the machine has none */
EXPORT int rumpcomp_tswifi_host( UD *p_pa, UD *p_size, UINT *p_clk_khz, UINT *p_intr )
{
	INT	n;
	BOOL	ok;

	W_UNSCHED(n);
	ok = knl_wifi5_host(p_pa, p_size, p_clk_khz, p_intr);
	W_SCHED(n);
	return ok ? 0 : NB_ENXIO;
}

/*
 * Whether the machine has the Wi-Fi (netsel.c, wifi.c): the host, and a
 * chip on it the system has the firmware of, as far as that is known
 */
EXPORT BOOL knl_wifi5_present( void )
{
	return w5_no_fw ? FALSE : knl_wifi5_host_there();
}

/* Whether the chip turned out to be one whose firmware the system does not include */
EXPORT BOOL knl_wifi5_no_firmware( void )
{
	return w5_no_fw;
}

EXPORT int rumpcomp_tswifi_intr_wait( UINT cookie )
{
	INT	n;
	ER	er;

	(void)cookie;
	W_UNSCHED(n);
	er = knl_wifi5_intr_wait();
	W_SCHED(n);
	return ( er >= E_OK ) ? 0 : NB_EINVAL;
}

/* ---------------------------------------------------------------- the files */

/* Record 'rec' of the object 'uuid' read whole into a new buffer */
LOCAL ER w5_read( CONST char *uuid, INT rec, UB **p_buf, UD *p_size )
{
	TS_UUID		u;
	T_OBREC		r[4];
	INT		i, cnt = 0;
	ID		key;
	SZ		asz = 0;
	UD		sz = 0;
	UB		*buf = NULL;
	ER		er;

	if ( ts_str_to_uuid(uuid, &u) < E_OK ) return E_PAR;
	key = ob_opn_obj(&u, OB_OP_R);
	if ( key <= 0 ) return (ER)key;
	er = ob_lst_rec(key, r, 4, &cnt);
	for ( i = 0; er >= E_OK && i < cnt; i++ ) {
		if ( r[i].recno == rec ) sz = r[i].size;
	}
	if ( er >= E_OK ) {
		if ( sz == 0 || sz > 8 * 1024 * 1024 ) {
			er = E_NOEXS;
		} else if ( ( buf = (UB *)Kmalloc((size_t)sz + 1) ) == NULL ) {
			er = E_NOMEM;
		} else {
			er = ob_rea_rec(key, rec, 0, buf, (SZ)sz, &asz);
			if ( er >= E_OK && (UD)asz != sz ) er = E_IO;
		}
	}
	ob_cls_obj(key);
	if ( er < E_OK ) {
		if ( buf != NULL ) Kfree(buf);
		return er;
	}
	buf[sz] = '\0';
	*p_buf = buf;
	*p_size = sz;
	return E_OK;
}

/*
 * bwfm_nvram_convert works in place and needs room in the buffer for the
 * padding and the length token after the settings. The settings read out
 * of the document have no comment lines left to give it that room, so
 * empty lines, which the conversion drops, are added after them.
 */
#define W5_NV_ROOM	12

/*
 * The settings' macaddr= is the same for every board. The firmware of the
 * Raspberry Pi writes the board's own address in the device tree, so it
 * takes that line's place when it is there; all zero means it was not written.
 */
LOCAL void w5_nv_mac( UB *nv, INT len )
{
	static CONST char	key[] = "macaddr=", hex[] = "0123456789abcdef";
	CONST UB	*m = knl_wifi5_board_mac();
	INT		i, k;

	if ( m == NULL ) {
		DLOG(WIFI, (UB *)"wifi: no address of the board's own in the device tree: the settings' is used\n");
		return;
	}
	for ( i = 0; i + 25 <= len; i++ ) {
		if ( i != 0 && nv[i - 1] != '\n' ) continue;
		for ( k = 0; k < 8 && nv[i + k] == (UB)key[k]; k++ ) ;
		if ( k < 8 ) continue;
		for ( k = 0; k < 6; k++ ) {
			nv[i + 8 + k * 3] = (UB)hex[m[k] >> 4];
			nv[i + 9 + k * 3] = (UB)hex[m[k] & 15];
		}
		DLOG(WIFI, (UB *)"wifi: the board's own address from the device tree: %02x:%02x:%02x:%02x:%02x:%02x\n",
			  m[0], m[1], m[2], m[3], m[4], m[5]);
		return;
	}
}

EXPORT int rumpcomp_tswifi_fw_open( CONST char *name, void **data, UD *size )
{
	UB	*buf = NULL, *nv;
	UD	sz = 0;
	INT	k, n, drop = 0, len;
	ER	er;

	for ( k = 0; k < (INT)( sizeof(w5_fw) / sizeof(w5_fw[0]) ); k++ ) {
		if ( knl_strcmp(name, w5_fw[k].name) == 0 ) break;
	}
	if ( k == (INT)( sizeof(w5_fw) / sizeof(w5_fw[0]) ) ) {
#ifdef RPI4
		if ( !w5_no_fw ) {
			DLOG(WIFI, (UB *)"wifi: the system does not include the firmware of this machine's chip (%s): no Wi-Fi on this machine\n", name);
		}
		w5_no_fw = TRUE;
#else
		DLOG(WIFI, (UB *)"wifi: file %s: not one the system has\n", name);
#endif
		return NB_ENOENT;
	}
	W_UNSCHED(n);
	er = w5_read(w5_fw[k].uuid, ( w5_fw[k].kind == W5_FW_NVRAM ) ? 0 : 1, &buf, &sz);
	W_SCHED(n);
	if ( er < E_OK ) {
		DLOG(WIFI, (UB *)"wifi: file %s: the object %s could not be read (%d)\n", name, w5_fw[k].uuid, (INT)er);
		return ( er == E_NOMEM ) ? NB_ENOMEM : NB_ENOENT;
	}
	if ( w5_fw[k].kind == W5_FW_NVRAM ) {
		nv = (UB *)Kmalloc((size_t)sz + 1 + W5_NV_ROOM);
		len = ( nv != NULL ) ? knl_wifi_nvram(buf, (SZ)sz, nv, (SZ)sz + 1, &drop) : E_NOMEM;
		Kfree(buf);
		if ( len < 0 ) {
			if ( nv != NULL ) Kfree(nv);
			DLOG(WIFI, (UB *)"wifi: file %s: the settings could not be read out of the document %s (%d)\n",
				  name, w5_fw[k].uuid, len);
			return NB_EINVAL;
		}
		DLOG(WIFI, (UB *)"wifi: file %s: %d bytes of settings out of the document %s (%d bytes), %d lines left out\n",
			  name, len, w5_fw[k].uuid, (INT)sz, drop);
		w5_nv_mac(nv, len);
		knl_memset(nv + len, '\n', W5_NV_ROOM);
		buf = nv;
		sz = (UD)len + W5_NV_ROOM;
	} else {
		DLOG(WIFI, (UB *)"wifi: file %s: %d bytes from the object %s\n", name, (INT)sz, w5_fw[k].uuid);
	}
	*data = buf;
	*size = sz;
	return 0;
}

EXPORT void rumpcomp_tswifi_fw_close( void *data, UD size )
{
	(void)size;
	if ( data != NULL ) Kfree(data);
}

/* ---------------------------------------------------------------- frames and words */

/* A frame bwfm0 received: to the manager, which does not wait */
EXPORT void rumpcomp_tswifi_input( CONST void *frame, UD len )
{
	knl_wifi_rx((CONST UB *)frame, (INT)len);
}

EXPORT void rumpcomp_tswifi_say( CONST char *s )
{
	DLOG(WIFI, (UB *)"%s", s);
}

#endif /* USE_WIFI && !X64 */
