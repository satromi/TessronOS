/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	se_power.c
 *	システム環境設定: 〈電源管理〉: the supply and the batteries, the limit of the clock
 *	and the watchdog, 再起動 and 電源を切る
 */

#include "sysenv_int.h"

LOCAL void fill_perf( void );

/*
 * 〈電源管理〉's supply and batteries. On a PC they are the ACPI's
 * device objects (OB_S_POWER, design 3.10.6): the AC adapter "acpower"
 * (ONLINE) and the batteries "battery0", "battery1" (PRESENT, STATE,
 * REMAINING, FULL, UNIT, CRITICAL), each one's record 1 read, and read
 * again when the object tells of a change of it -- the firmware's
 * notifications of the adapter and the batteries, and the kernel's own
 * reading of the batteries every 30 seconds for the firmware that tells
 * nothing. Two batteries are shown as one, their charges added. With no
 * such objects (a Raspberry Pi) the machine runs off its supply.
 */
#define PW_NOBJ		6
#define PW_NTF		30		/* the ids of the notices: PW_NTF and the object's index */

typedef struct {
	TS_UUID	u;
	char	name[16];
	ID	key;			/* opened for its notices: the adapter and the batteries */
} PWOBJ;

LOCAL PWOBJ	pw_obj[PW_NOBJ];
LOCAL INT	npw = -1;		/* -1 not yet looked for */
LOCAL char	pw_said[CF_VAL_MAX * 3];

/* The power objects found, and those that tell of the supply watched */
LOCAL void pw_find( void )
{
	TS_UUID		*ids = NULL;
	T_OBREF		r;
	T_OBNTF		req;
	PWOBJ		*p;
	INT		cnt, i;

	npw = 0;
	cnt = ui_lst_obj(OB_T_DEVICE, OB_S_POWER, &ids);
	for ( i = 0; i < cnt && npw < PW_NOBJ; i++ ) {
		if ( ob_ref_obj(&ids[i], &r) < E_OK ) continue;
		p = &pw_obj[npw];
		memset(p, 0, sizeof(*p));
		p->u = ids[i];
		(void)ob_ref_nam(&ids[i], (UB *)p->name, (SZ)sizeof(p->name), NULL);	/* "battery0": the system's short names */
		if ( strcmp(p->name, "acpower") == 0 || strncmp(p->name, "battery", 7) == 0 ) {
			p->key = ob_opn_obj(&p->u, OB_OP_ATRRD);
			memset(&req, 0, sizeof(req));
			req.events = OB_E_CHANGE;
			req.id = PW_NTF + npw;
			if ( p->key > 0 && ob_ntf_evt(p->key, OB_PW_STATE, &req, ui.port) <= 0 ) {
				ob_cls_obj(p->key);
				p->key = 0;
			}
		}
		npw++;
	}
	free(ids);
}

/* An object's state, into text: its length, 0 when it cannot be read */
LOCAL INT pw_rec( PWOBJ *p )
{
	INT	len = rec_of(&p->u, OB_PW_STATE);

	return ( len > 0 ) ? len : 0;
}

/* A number of the state, -1 when it is not there */
LOCAL INT pw_num( INT len, CONST char *key )
{
	char	v[CF_VAL_MAX];

	return ( len > 0 && cf_get(text, len, key, 0, v, sizeof(v)) ) ? cf_num(v, -1) : -1;
}

/* A charge, in Wh with two places, or in mAh */
LOCAL void charge_of( INT amount, BOOL mah, char *s, INT max )
{
	if ( mah ) {
		snprintf(s, (size_t)max, "%dmAh", amount);
	} else {
		snprintf(s, (size_t)max, "%d.%02dWh", amount / 1000, ( amount % 1000 ) / 10);
	}
}

LOCAL void fill_supply( void )
{
	char	v[CF_VAL_MAX], now[32], bat[CF_VAL_MAX * 2], a[24], b[24], said[CF_VAL_MAX * 3];
	INT	i, len, nbat = 0, npresent = 0, online = -1, rem = 0, full = 0, pc = -1, k;
	BOOL	mah = FALSE, unit_set = FALSE, dis = FALSE, chg = FALSE, notfull = FALSE, crit = FALSE;

	if ( npw < 0 ) pw_find();
	for ( i = 0; i < npw; i++ ) {
		PWOBJ	*p = &pw_obj[i];

		if ( strcmp(p->name, "acpower") == 0 ) {
			len = pw_rec(p);
			if ( len > 0 ) online = pw_num(len, "ONLINE");
			continue;
		}
		if ( strncmp(p->name, "battery", 7) != 0 ) continue;
		nbat++;
		len = pw_rec(p);
		if ( pw_num(len, "PRESENT") != 1 ) continue;
		npresent++;
		v[0] = 0;
		(void)cf_get(text, len, "STATE", 0, v, sizeof(v));
		if ( strcmp(v, "discharging") == 0 ) {
			dis = TRUE;
		} else if ( strcmp(v, "charging") == 0 ) {
			chg = TRUE;
		} else if ( strcmp(v, "full") != 0 ) {
			notfull = TRUE;
		}
		if ( pw_num(len, "CRITICAL") == 1 ) crit = TRUE;
		if ( pc < 0 ) pc = pw_num(len, "PERCENT");
		(void)cf_get(text, len, "UNIT", 0, v, sizeof(v));
		if ( !unit_set ) {
			mah = (BOOL)( strcmp(v, "mAh") == 0 );
			unit_set = TRUE;
		} else if ( mah != (BOOL)( strcmp(v, "mAh") == 0 ) ) {
			continue;			/* a charge in the other unit is not added */
		}
		k = pw_num(len, "FULL");
		if ( k <= 0 ) k = pw_num(len, "DESIGN");
		if ( k > 0 && pw_num(len, "REMAINING") >= 0 ) {
			full += k;
			rem += pw_num(len, "REMAINING");
		}
	}

	/* the adapter's word, else a battery that discharges: the machine runs off it */
	snprintf(now, sizeof(now), "%s", ( online == 0 || ( online < 0 && dis ) ) ? "バッテリ" : "ＡＣ電源");
	if ( nbat == 0 ) {
		snprintf(bat, sizeof(bat), "なし");
	} else if ( npresent == 0 ) {
		snprintf(bat, sizeof(bat), "バッテリが入っていません");
	} else {
		if ( full > 0 ) pc = (INT)( (D)rem * 100 / full );
		if ( pc > 100 ) pc = 100;
		if ( pc >= 0 ) {
			snprintf(bat, sizeof(bat), "%d%%　", pc);
		} else {
			snprintf(bat, sizeof(bat), "（残量不明）　");
		}
		strncat(bat, dis ? "放電中" : chg ? "充電中" : notfull ? "充電していません" : "満充電",
			sizeof(bat) - strlen(bat) - 1);
		if ( crit ) strncat(bat, "（残りわずか）", sizeof(bat) - strlen(bat) - 1);
		if ( full > 0 ) {
			charge_of(rem, mah, a, sizeof(a));
			charge_of(full, mah, b, sizeof(b));
			snprintf(v, sizeof(v), "　残り %s（満充電 %s）", a, b);
			strncat(bat, v, sizeof(bat) - strlen(bat) - 1);
		}
	}
	ui_set_text(&ui, P_POWER_NOW, now);
	ui_set_text(&ui, P_BATTERY, bat);

	/* what the firmware tells of power, when it tells anything */
	if ( npw > 0 ) {
		CONST char	*nm[] = { "battery", "acpower" };
		CONST char	*jp[] = { "バッテリ", "ＡＣアダプタ" };
		char		pm[CF_VAL_MAX * 2];
		INT		j, m = 0;

		/* ＡＣＰＩ, and what it tells of when that fits the box: the battery and the adapter */
		snprintf(pm, sizeof(pm), "ＡＣＰＩ");
		for ( j = 0; j < 2; j++ ) {
			for ( i = 0; i < npw && strncmp(pw_obj[i].name, nm[j], strlen(nm[j])) != 0; i++ ) ;
			if ( i >= npw ) continue;
			strncat(pm, ( m++ == 0 ) ? "（" : "、", sizeof(pm) - strlen(pm) - 1);
			strncat(pm, jp[j], sizeof(pm) - strlen(pm) - 1);
		}
		if ( m > 0 ) strncat(pm, "）", sizeof(pm) - strlen(pm) - 1);
		ui_set_text(&ui, P_PM, pm);
	} else {
		ui_set_text(&ui, P_PM, "対応しない");
	}

	snprintf(said, sizeof(said), "%s / %s", now, bat);
	if ( strcmp(said, pw_said) != 0 ) {
		/* told when it changes, for the tests of the screen */
		snprintf(pw_said, sizeof(pw_said), "%s", said);
		DLOG(APP, (CONST UB *)"sysenv: power ");
		DLOG(APP, (CONST UB *)pw_said);
		DLOG(APP, (CONST UB *)"\n");
	}
}

/* A notice of the adapter or a battery: the supply read again */
EXPORT BOOL pw_told( CONST T_OBNTM *m )
{
	if ( npw <= 0 || m->id < PW_NTF || m->id >= PW_NTF + npw ) return FALSE;
	fill_supply();
	return TRUE;
}

EXPORT void pw_close( void )
{
	INT	i;

	for ( i = 0; i < npw; i++ ) {
		if ( pw_obj[i].key > 0 ) ob_cls_obj(pw_obj[i].key);
		pw_obj[i].key = 0;
	}
}

/*
 * The machine's sleep, where it has one (the system object says): the
 * button スリープ and the rows of the power button and the lid, which
 * stand where the row of the processors' limit stands on a machine that
 * has that row. Shown or hidden only while 〈電源管理〉 is shown, as
 * row_show says why; the page shown again does it again (power_sheet).
 */
EXPORT void sleep_rows( void )
{
	char	v[CF_VAL_MAX];
	INT	len = sys_rec(OB_SYS_POWER);
	BOOL	can = ( len > 0 && cf_get(text, len, "CAN", 0, v, sizeof(v)) && strstr(v, "SLEEP") != NULL );

	if ( can ) {
		ui_set_value(&ui, P_BTN_SLEEP, cf_get(text, len, "BUTTON_SLEEP", 0, v, sizeof(v)) && cf_num(v, 0) != 0);
		ui_set_value(&ui, P_LID_SLEEP, cf_get(text, len, "LID_SLEEP", 0, v, sizeof(v)) && cf_num(v, 0) != 0);
	}
	if ( ui_sheet(&ui) != S_POWER ) return;
	ui_show(&ui, P_SLEEP, can);
	ui_show(&ui, P_BTN_LBL, can);
	ui_show(&ui, P_BTN_SLEEP, can);
	ui_show(&ui, P_LID_LBL, can);
	ui_show(&ui, P_LID_SLEEP, can);
}

EXPORT void fill_power( void )
{
	char	v[CF_VAL_MAX];
	INT	len;

	fill_supply();
	len = sys_rec(OB_SYS_POWER);
	if ( len <= 0 || !cf_get(text, len, "CAN", 0, v, sizeof(v)) || strstr(v, "RESTART") == NULL ) {
		ui_off(&ui, P_RESTART, TRUE);
		ui_off(&ui, P_OFF, TRUE);
	}
	sleep_rows();
	fill_perf();
}

/*
 * 〈電源管理〉's clock and watchdog. The machine's settings CPU_MHZ (the
 * limit in MHz, 0 the most the firmware allows, CPU_DEFAULT with no
 * line) and WATCHDOG (seconds, 0 off) are what the system takes; what
 * it made of them is read back from the system object's record of the
 * hardware (OB_SYS_HW), which the firmware's answers fill.
 */
#define CPU_DEFAULT	1800
#define WD_DEFAULT	30
#define PERF_MS		2000		/* the state read again every two seconds while shown */
#define PERF_SOON_MS	600		/* and soon after a setting, once the system has taken it */

LOCAL CONST INT	cpu_mhz_of[] = { 1500, 1800, 2000, 2200, 0 };
#define NCPU		( (INT)( sizeof(cpu_mhz_of) / sizeof(cpu_mhz_of[0]) ) )

EXPORT UD	perf_at;		/* when the state is read again */
LOCAL char	perf_said[CF_VAL_MAX * 2];

/* A rate in Hz of the record, in MHz: 2.4GHz is beyond what cf_num's INT holds; 0 when not a number */
LOCAL INT mhz_of( INT len, CONST char *key )
{
	char	v[CF_VAL_MAX];
	UINT	u = 0;
	INT	i;

	if ( len <= 0 || !cf_get(text, len, key, 0, v, sizeof(v)) ) return 0;
	for ( i = 0; v[i] >= '0' && v[i] <= '9'; i++ ) u = u * 10 + (UINT)( v[i] - '0' );
	return ( i > 0 && v[i] == 0 ) ? (INT)( u / 1000000 ) : 0;
}

/*
 * A row of words and a box shown or not, changed only when it changes:
 * the state is read every two seconds. Only while 〈電源管理〉 is shown:
 * the parts of a sheet not shown read as not shown, and the window
 * manager does not take a part hidden then (part.c); one hidden while
 * its sheet is shown stays hidden as the tags go from sheet to sheet.
 * The page shown again (UI_EV_SHEET) sets the rows again (power_sheet).
 */
LOCAL INT	clock_row = -1, supply_row = -1, limit_row = -1;

LOCAL void row_show( INT *was, INT label, INT box, BOOL shown )
{
	if ( *was == (INT)shown || ui_sheet(&ui) != S_POWER ) return;
	*was = (INT)shown;
	ui_show(&ui, label, shown);
	ui_show(&ui, box, shown);
}

EXPORT void fill_perf_state( void )
{
	char	v[CF_VAL_MAX], s[CF_VAL_MAX * 2], w[CF_VAL_MAX + 16];
	INT	len = sys_rec(OB_SYS_HW), hz, lim, mx, base;
	UINT	thr;
	BOOL	known;

	perf_at = ui_now() + PERF_MS;
	hz = mhz_of(len, "ARM_HZ");
	mx = mhz_of(len, "ARM_MAX_HZ");
	base = -1;
	lim = ( len > 0 && cf_get(text, len, "ARM_LIMIT_MHZ", 0, v, sizeof(v)) ) ? cf_num(v, -1) : -1;
#if CPU_BY_FIRMWARE
	/*
	 * A PC's clock in MHz: the mean of the processors over the last half
	 * second, from their counters (CLOCK_MHZ, as /proc/cpuinfo's cpu MHz),
	 * and the base and turbo clocks they name; none on a virtual machine
	 */
	lim = -1;				/* kept but not used: no limit to show */
	if ( len > 0 && cf_get(text, len, "CLOCK_MHZ", 0, v, sizeof(v)) ) hz = cf_num(v, 0);
	if ( len > 0 && cf_get(text, len, "TURBO_MHZ", 0, v, sizeof(v)) ) mx = cf_num(v, 0);
	if ( len > 0 && cf_get(text, len, "BASE_MHZ", 0, v, sizeof(v)) ) base = cf_num(v, -1);
	row_show(&clock_row, P_CPU_NOW_LBL, P_CPU_NOW, hz > 0);
#else
	row_show(&clock_row, P_CPU_NOW_LBL, P_CPU_NOW, TRUE);	/* the limit is shown in it, whatever the clock */
#endif
	if ( hz > 0 ) {
		snprintf(s, sizeof(s), "%dMHz", hz);
	} else {
		snprintf(s, sizeof(s), "（不明）");
	}
	if ( lim == 0 ) {
		strncat(s, "　上限 最大", sizeof(s) - strlen(s) - 1);
	} else if ( lim > 0 ) {
		snprintf(w, sizeof(w), "　上限 %dMHz", lim);
		strncat(s, w, sizeof(s) - strlen(s) - 1);
	}
	if ( base > 0 && mx > 0 ) {
		snprintf(w, sizeof(w), "（基本 %dMHz、最大 %dMHz）", base, mx);
		strncat(s, w, sizeof(s) - strlen(s) - 1);
	} else if ( mx > 0 ) {
		snprintf(w, sizeof(w), "（最大 %dMHz）", mx);
		strncat(s, w, sizeof(s) - strlen(s) - 1);
	}
	if ( len > 0 && cf_get(text, len, "TEMPERATURE", 0, v, sizeof(v)) && strcmp(v, "unknown") != 0 ) {
		snprintf(w, sizeof(w), "　%s℃", v);
		strncat(s, w, sizeof(s) - strlen(s) - 1);
	}
	ui_set_text(&ui, P_CPU_NOW, s);
	if ( strcmp(s, perf_said) != 0 ) {
		/* told when it changes, for the tests of the screen */
		snprintf(perf_said, sizeof(perf_said), "%s", s);
		DLOG(APP, (CONST UB *)"sysenv: clock ");
		DLOG(APP, (CONST UB *)s);
		DLOG(APP, (CONST UB *)"\n");
	}

	thr = ( len > 0 && cf_get(text, len, "THROTTLED", 0, v, sizeof(v)) ) ? (UINT)cf_num(v, 0) : 0;
	/* the supply as the Raspberry Pi's firmware tells it; the row not shown where nothing tells it */
	known = (BOOL)( len > 0 && cf_get(text, len, "UNDERVOLT", 0, v, sizeof(v)) && strcmp(v, "unknown") != 0 );
	row_show(&supply_row, P_SUPPLY_LBL, P_SUPPLY, known);
	if ( !known ) {
		snprintf(s, sizeof(s), "（不明）");
	} else if ( strcmp(v, "now") == 0 ) {
		snprintf(s, sizeof(s), "低電圧（電源が足りません）");
	} else if ( strcmp(v, "before") == 0 ) {
		snprintf(s, sizeof(s), "正常（起動後に低電圧がありました）");
	} else {
		snprintf(s, sizeof(s), "正常");
	}
	if ( thr & 0x6U ) {
		strncat(s, "　クロック制限中", sizeof(s) - strlen(s) - 1);
	}
	ui_set_text(&ui, P_SUPPLY, s);
}

LOCAL void fill_perf( void )
{
	char	v[CF_VAL_MAX];
	INT	mhz = CPU_DEFAULT, wd = WD_DEFAULT, i, f[1];

	if ( dev_get("CPU_MHZ", v, sizeof(v)) ) {
		mhz = cf_num(v, CPU_DEFAULT);
		if ( mhz < 0 ) mhz = CPU_DEFAULT;
	}
	for ( i = 0; i < NCPU && cpu_mhz_of[i] != mhz; i++ ) ;
#if CPU_BY_FIRMWARE
	/* the processor and its firmware choose the clock: no limit to choose, the row not shown */
	ui_set_value(&ui, P_CPU_MAX, 0);
	if ( limit_row != 0 && ui_sheet(&ui) == S_POWER ) {
		limit_row = 0;
		ui_show(&ui, P_CPU_MAX_LBL, FALSE);
		ui_show(&ui, P_CPU_MAX, FALSE);
		ui_show(&ui, P_CPU_NOTE, FALSE);
	}
#else
	ui_set_value(&ui, P_CPU_MAX, ( i < NCPU ) ? i + 1 : 0);
#endif
	if ( dev_get("WATCHDOG", v, sizeof(v)) ) {
		wd = cf_num(v, WD_DEFAULT);
		if ( wd < 0 ) wd = WD_DEFAULT;
	}
	ui_set_value(&ui, P_WD_ON, wd > 0);
	f[0] = ( wd > 0 ) ? wd : WD_DEFAULT;
	ui_set_fields(&ui, P_WD_SEC, f, 1);
	ui_off(&ui, P_WD_SEC, wd <= 0);
	{
		char	s[80];

		snprintf(s, sizeof(s), "sysenv: settings CPU_MHZ %d WATCHDOG %d\n", mhz, wd);
		DLOG(APP, (CONST UB *)s);
	}
	fill_perf_state();
}

/* 〈電源管理〉 shown: the rows that are not to be shown hidden now that they can be, and the state read */
EXPORT void power_sheet( void )
{
	clock_row = supply_row = limit_row = -1;
	sleep_rows();
	fill_perf();
}

EXPORT void power( BOOL restart )
{
	CONST char *l[3];

	l[0] = restart ? "システムを再起動します。" : "システムを終了して電源を切ります。";
	l[1] = "開いているウィンドウは保存して閉じます。";
	l[2] = restart ? "再起動" : "電源を切る";
	if ( ui_ask(&ui, PN_POWER, l, 3) != B_POWER ) return;
	if ( sys_write(OB_SYS_POWER, restart ? "RESTART" : "OFF") < E_OK ) {
		tell("電源の操作ができません。");
		return;
	}
	closing = TRUE;
}

/*
 * The limit of the clock and the watchdog kept in the machine's
 * settings, which the system takes as it sees them written: the person
 * at the machine may set both (design 8.7.1), as the settings object
 * lets the users' group write it.
 */
EXPORT void perf_set( void )
{
	INT	k = ui_value(&ui, P_CPU_MAX) - 1, f[1] = { WD_DEFAULT }, wd;
	char	v[16], s[80];
	ER	er = E_OK;

#if CPU_BY_FIRMWARE
	k = -1;					/* the clock is the firmware's: nothing kept for it */
#endif
	if ( k >= 0 && k < NCPU ) {
		snprintf(v, sizeof(v), "%d", cpu_mhz_of[k]);
		er = dev_put("CPU_MHZ", v);
	}
	(void)ui_fields(&ui, P_WD_SEC, f, 1);
	wd = ( ui_value(&ui, P_WD_ON) != 0 ) ? f[0] : 0;
	if ( wd != 0 && wd < 5 ) wd = 5;
	if ( wd > 3600 ) wd = 3600;
	snprintf(v, sizeof(v), "%d", wd);
	if ( er >= E_OK ) er = dev_put("WATCHDOG", v);
#if CPU_BY_FIRMWARE
	/* the power button and the lid: kept with the settings, and told to the system now */
	{
		INT	b = ui_value(&ui, P_BTN_SLEEP) != 0, l = ui_value(&ui, P_LID_SLEEP) != 0;
		char	p[32];

		if ( er >= E_OK ) er = dev_put("BUTTON_SLEEP", b ? "1" : "0");
		if ( er >= E_OK ) er = dev_put("LID_SLEEP", l ? "1" : "0");
		snprintf(p, sizeof(p), "POLICY %d %d", b, l);
		(void)sys_write(OB_SYS_POWER, p);
	}
#endif
	snprintf(s, sizeof(s), "sysenv: performance CPU_MHZ %d WATCHDOG %d (%d)\n",
		 ( k >= 0 && k < NCPU ) ? cpu_mhz_of[k] : -1, wd, (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_OACV ) {
		tell("機器の設定を変更する権限がありません。");
	} else if ( er < E_OK ) {
		tell("設定した内容が保存できません。");
	}
	perf_at = ui_now() + PERF_SOON_MS;	/* the state read again once it is taken */
}
