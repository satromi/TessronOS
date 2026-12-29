/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wifi_user.c (x64 PC)
 *	What OpenBSD's IEEE 802.11 layer and its drivers of the Wi-Fi card
 *	(device/net/wifi/obsd) have of the system above the card (design
 *	9.6.9): the firmware read from its object on the system volume, and
 *	the frames the card received, given to the Wi-Fi manager (wifi.c).
 *	The card itself is device/net/wifi/wifi_pci.c's.
 */

#include <sys/machine.h>

#ifdef X64

#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/dlog.h>
#include <ts/ob.h>
#include <ts/uuid.h>
#include <ts/sysdef.h>
#include "network/wifi/wifi_ext.h"
#include "tstdlib.h"
#include "wifi_user.h"

/* NetBSD's errno values the hypercalls answer with */
#define NB_ENOENT	2
#define NB_ENOMEM	12

/* The firmware a card asks for by name, and the object that holds it */
typedef struct {
	CONST char	*name;
	CONST char	*uuid;
} WIFI_FW;

LOCAL CONST WIFI_FW	wifi_fw[] = {
	{ "iwm-8265-36",		SYSDEF_FW_IWM8265_36 },	/* OpenBSD's iwm: API 36 */
	{ "iwx-cc-a0-77",		SYSDEF_FW_IWXCC_77 },	/* OpenBSD's iwx: the AX200's, API 77 */
	{ "iwx-Qu-b0-hr-b0-77",		SYSDEF_FW_IWXQUB_77 },	/* the AX201's, by the chip's revision */
	{ "iwx-Qu-c0-hr-b0-77",		SYSDEF_FW_IWXQUC_77 },
	{ "iwx-QuZ-a0-hr-b0-77",	SYSDEF_FW_IWXQUZ_77 },
	{ "iwx-ty-a0-gf-a0-77",		SYSDEF_FW_IWXTY_77 },	/* the AX210's */
	{ "iwx-ty-a0-gf-a0.pnvm",	SYSDEF_FW_IWXTY_PNVM },
	{ "iwx-so-a0-gf-a0-77",		SYSDEF_FW_IWXSO_77 },	/* the AX210 of other subsystems, the AX211 */
	{ "iwx-so-a0-gf-a0.pnvm",	SYSDEF_FW_IWXSO_PNVM },
	{ "iwx-so-a0-gf4-a0-77",	SYSDEF_FW_IWXSOGF4_77 },	/* on the AX211's PCI IDs, by the card's radio */
	{ "iwx-so-a0-gf4-a0.pnvm",	SYSDEF_FW_IWXSOGF4_PNVM },
	{ "iwx-so-a0-hr-b0-77",		SYSDEF_FW_IWXSOHR_77 },
	{ "iwx-so-a0-jf-b0-77",		SYSDEF_FW_IWXSOJF_77 },
	{ "iwx-Qu-b0-jf-b0-77",	SYSDEF_FW_IWXQUBJF_77 },
	{ "iwx-Qu-c0-jf-b0-77",	SYSDEF_FW_IWXQUCJF_77 },
	{ "iwx-QuZ-a0-jf-b0-77",	SYSDEF_FW_IWXQUZJF_77 },
	{ "iwm-3160-17",		SYSDEF_FW_IWM3160_17 },
	{ "iwm-3168-29",		SYSDEF_FW_IWM3168_29 },
	{ "iwm-7260-17",		SYSDEF_FW_IWM7260_17 },
	{ "iwm-7265-17",		SYSDEF_FW_IWM7265_17 },
	{ "iwm-7265D-29",		SYSDEF_FW_IWM7265D_29 },
	{ "iwm-8000C-36",		SYSDEF_FW_IWM8000C_36 },
	{ "iwm-9000-46",		SYSDEF_FW_IWM9000_46 },
	{ "iwm-9260-46",		SYSDEF_FW_IWM9260_46 },
	{ "mwx-mt7961_patch_mcu_1_2_hdr", SYSDEF_FW_MWX7961_PATCH },	/* OpenBSD's mwx: the MT7921's */
	{ "mwx-mt7961_ram_code_1",	SYSDEF_FW_MWX7961_RAM },
	{ "mwx-mt7961_patch_mcu_1a_2_hdr", SYSDEF_FW_MWX7920_PATCH },	/* the MT7920's, which has the MT7921's PCI ID */
	{ "mwx-mt7961_ram_code_1a",	SYSDEF_FW_MWX7920_RAM },
	{ "mwx-mt7922_patch_mcu_1_1_hdr", SYSDEF_FW_MWX7922_PATCH },	/* the MT7922's */
	{ "mwx-mt7922_ram_code_1",	SYSDEF_FW_MWX7922_RAM },
	{ "athx-qca6174-firmware-6",	SYSDEF_FW_ATHX6174_FW },	/* athx: the QCA6174's firmware-6.bin */
	{ "athx-qca6174-board-2",	SYSDEF_FW_ATHX6174_BD },	/* and its boards' data, board-2.bin */
};

/* ---------------------------------------------------------------- the firmware */

/*
 * The firmware the driver asks for, read whole from its object: 0 and
 * the bytes (Kmalloc), or ENOENT. Waits for the disk.
 */
EXPORT int rumpcomp_tswifi_fw_open( CONST char *name, void **data, UD *size )
{
	TS_UUID		u;
	T_OBREC		r[4];
	INT		i, k, cnt = 0;
	ID		key = E_NOEXS;
	SZ		asz = 0;
	UD		sz = 0;
	UB		*buf = NULL;
	ER		er = E_NOEXS;

	for ( k = 0; k < (INT)( sizeof(wifi_fw) / sizeof(wifi_fw[0]) ); k++ ) {
		for ( i = 0; name[i] != '\0' && name[i] == wifi_fw[k].name[i]; i++ ) ;
		if ( name[i] == '\0' && wifi_fw[k].name[i] == '\0' ) break;
	}
	if ( k == (INT)( sizeof(wifi_fw) / sizeof(wifi_fw[0]) ) ) {
		DLOG(WIFI, (UB *)"wifi: firmware %s: not one the system has\n", name);
		return NB_ENOENT;
	}
	if ( ts_str_to_uuid(wifi_fw[k].uuid, &u) >= E_OK ) {
		key = ob_opn_obj(&u, OB_OP_R);		/* the record read, and the list of records for its size */
	}
	if ( key > 0 ) {
		er = ob_lst_rec(key, r, 4, &cnt);
		for ( i = 0; er >= E_OK && i < cnt; i++ ) {
			if ( r[i].recno == 1 ) sz = r[i].size;
		}
		if ( sz == 0 || sz > 8 * 1024 * 1024 ) {
			er = E_NOEXS;
		} else if ( ( buf = (UB *)Kmalloc((size_t)sz) ) == NULL ) {
			er = E_NOMEM;
		} else {
			er = ob_rea_rec(key, 1, 0, buf, (SZ)sz, &asz);
			if ( er >= E_OK && (UD)asz != sz ) er = E_IO;
		}
		ob_cls_obj(key);
	} else {
		er = (ER)key;
	}
	if ( er < E_OK ) {
		if ( buf != NULL ) Kfree(buf);
		DLOG(WIFI, (UB *)"wifi: firmware %s: the object %s could not be read (%d)\n",
			  name, wifi_fw[k].uuid, (INT)er);
		return ( er == E_NOMEM ) ? NB_ENOMEM : NB_ENOENT;
	}
	DLOG(WIFI, (UB *)"wifi: firmware %s: %d bytes from the object %s\n", name, (INT)sz, wifi_fw[k].uuid);
	knl_wifi_irq_watch();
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

/* A frame the card's interface received: to the manager, which does not wait */
EXPORT void rumpcomp_tswifi_input( CONST void *frame, UD len )
{
	knl_wifi_rx((CONST UB *)frame, (INT)len);
}

EXPORT void rumpcomp_tswifi_say( CONST char *s )
{
	DLOG(WIFI, (UB *)"%s", s);
}

#endif /* X64 */
