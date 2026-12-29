/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	se_cpu.c
 *	システム環境設定: 〈プロセッサ〉: the processors' roles, and the processor each
 *	device's interrupts go to
 */

#include "sysenv_int.h"

/*
 * 〈プロセッサ〉: each processor's role and the devices' interrupts, from
 * the system object's record of the system (CPUS, CPU_CHORE, CPU_RT, IRQ),
 * which says what the system took. A role is kept in the machine's
 * settings (CPU_CHORE, CPU_RT) and taken by the system as it is written;
 * the processor of a device's interrupts is an attribute of the device's
 * object (irq.cpu), which the system keeps for the next start.
 */
#define ROLE_PLAIN	1
#define ROLE_CHORE	2
#define ROLE_RT		3
#define CPU_LIMIT	1024		/* the most processors the system runs (CNF_MAX_PRCID of the PC) */

/* The processors and the devices' interrupts, as many as the system object names */
LOCAL INT	ncpu_shown;
LOCAL UB	*cpu_role = NULL;
LOCAL char	(*cpu_line)[48] = NULL;
LOCAL INT	nirq;
LOCAL char	(*irq_name)[16] = NULL;
LOCAL TS_UUID	*irq_uuid = NULL;
LOCAL INT	*irq_want = NULL;
LOCAL char	**irq_line = NULL;

/* len bytes of "1,3-4" into the roles, however long the list is */
LOCAL void roles_of( CONST UB *s, INT len, UB role )
{
	INT	i = 0, a, b;

	while ( s != NULL && i < len ) {
		while ( i < len && ( s[i] == ' ' || s[i] == ',' || s[i] == '\t' ) ) i++;
		if ( i >= len ) break;
		if ( s[i] < '0' || s[i] > '9' ) {
			while ( i < len && s[i] != ',' && s[i] != ' ' ) i++;
			continue;
		}
		for ( a = 0; i < len && s[i] >= '0' && s[i] <= '9'; i++ ) {
			if ( a <= ncpu_shown ) a = a * 10 + ( s[i] - '0' );
		}
		b = a;
		if ( i < len && s[i] == '-' ) {
			for ( i++, b = 0; i < len && s[i] >= '0' && s[i] <= '9'; i++ ) {
				if ( b <= ncpu_shown ) b = b * 10 + ( s[i] - '0' );
			}
		}
		if ( b > ncpu_shown ) b = ncpu_shown;
		for ( ; a <= b; a++ ) {
			if ( a >= 1 ) cpu_role[a - 1] = role;
		}
	}
}

/*
 * The processors of a role, as the settings write them: runs as n-m
 * ("2,4-63"), in a string of its own (free it) as long as it needs
 */
LOCAL char *roles_text( UB role )
{
	INT	i, j, n = 0, max = 16;
	char	*out = (char *)malloc((size_t)max), *o;

	if ( out == NULL ) return NULL;
	out[0] = 0;
	for ( i = 0; i < ncpu_shown; i = j + 1 ) {
		if ( cpu_role[i] != role ) {
			j = i;
			continue;
		}
		for ( j = i; j + 1 < ncpu_shown && cpu_role[j + 1] == role; j++ ) ;
		if ( n + 24 > max ) {
			max *= 2;
			o = (char *)realloc(out, (size_t)max);
			if ( o == NULL ) {
				free(out);
				return NULL;
			}
			out = o;
		}
		n += snprintf(out + n, (size_t)( max - n ), ( j > i ) ? "%s%d-%d" : "%s%d", ( n > 0 ) ? "," : "",
			      i + 1, j + 1);
	}
	return out;
}

LOCAL void cpu_lines( void )
{
	CONST char	**nm = (CONST char **)malloc(sizeof(char *) * (size_t)ncpu_shown);
	INT		i;

	if ( nm == NULL ) return;
	for ( i = 0; i < ncpu_shown; i++ ) {
		snprintf(cpu_line[i], sizeof(cpu_line[i]), "ＰＲＣ%d\t%s", i + 1,
			 ( i == 0 ) ? "雑務（システムタイマ）"
			 : ( cpu_role[i] == ROLE_CHORE ) ? "雑務"
			 : ( cpu_role[i] == ROLE_RT ) ? "実時間" : "普通");
		nm[i] = cpu_line[i];
	}
	ui_names(&ui, P_CPU_LIST, nm, ncpu_shown);
	free((void *)nm);
}

/* The arrays of the page made as large as the processors and the devices there are */
LOCAL BOOL cpu_room( INT ncpu, INT ndev )
{
	free(cpu_role);
	free(cpu_line);
	free(irq_name);
	free(irq_uuid);
	free(irq_want);
	cpu_role = (UB *)calloc((size_t)ncpu, sizeof(UB));
	cpu_line = malloc(sizeof(*cpu_line) * (size_t)ncpu);
	irq_name = malloc(sizeof(*irq_name) * (size_t)( ( ndev > 0 ) ? ndev : 1 ));
	irq_uuid = (TS_UUID *)malloc(sizeof(TS_UUID) * (size_t)( ( ndev > 0 ) ? ndev : 1 ));
	irq_want = (INT *)malloc(sizeof(INT) * (size_t)( ( ndev > 0 ) ? ndev : 1 ));
	return (BOOL)( cpu_role != NULL && cpu_line != NULL && irq_name != NULL && irq_uuid != NULL
		       && irq_want != NULL );
}

EXPORT void fill_cpu( void )
{
	char	v[CF_VAL_MAX], w[48], **lines = NULL, *c, *r;
	CONST char **nm;
	CONST UB *rv;
	INT	len = sys_rec(OB_SYS_INFO), i, k, cur = ui_value(&ui, P_CPU_LIST), nl, rl;

	ncpu_shown = ( len > 0 && cf_get(text, len, "CPUS", 0, v, sizeof(v)) ) ? cf_num(v, 1) : 1;
	if ( ncpu_shown < 1 ) ncpu_shown = 1;
	if ( ncpu_shown > CPU_LIMIT ) ncpu_shown = CPU_LIMIT;
	/* IRQ name uuid want intno:prc,...: each line whole, however many interrupts it names */
	lines_free(irq_line, nirq);
	irq_line = NULL;
	nirq = 0;
	nl = ( len > 0 ) ? lines_of(text, len, "IRQ", &lines) : 0;
	if ( !cpu_room(ncpu_shown, nl) ) {
		lines_free(lines, nl);
		ncpu_shown = 0;
		return;
	}
	for ( i = 0; i < ncpu_shown; i++ ) cpu_role[i] = ROLE_PLAIN;
	/* the roles' lists read where they stand in the record, however long */
	if ( len > 0 && cf_find(text, len, "CPU_CHORE", 0, &rv, &rl) ) roles_of(rv, rl, ROLE_CHORE);
	if ( len > 0 && cf_find(text, len, "CPU_RT", 0, &rv, &rl) ) roles_of(rv, rl, ROLE_RT);
	cpu_role[0] = ROLE_CHORE;

	irq_line = (char **)calloc((size_t)( ( nl > 0 ) ? nl : 1 ), sizeof(char *));
	nm = (CONST char **)malloc(sizeof(char *) * (size_t)( ( nl > 0 ) ? nl : 1 ));
	for ( k = 0; irq_line != NULL && nm != NULL && k < nl; k++ ) {
		CONST UB	*at = (CONST UB *)"";
		INT		atl = 0;
		size_t		k2;
		char		us[48];

		if ( !cf_word(lines[k], 0, irq_name[nirq], sizeof(irq_name[nirq])) || !cf_word(lines[k], 1, us, sizeof(us))
		  || !cf_word(lines[k], 2, w, sizeof(w)) ) continue;
		(void)cf_wfind((CONST UB *)lines[k], (INT)strlen(lines[k]), 3, &at, &atl);
		if ( ui_uuid(us, &irq_uuid[nirq]) < E_OK ) memset(&irq_uuid[nirq], 0, sizeof(TS_UUID));
		irq_want[nirq] = cf_num(w, 0);
		k2 = strlen(irq_name[nirq]) + (size_t)atl + 32;
		irq_line[nirq] = (char *)malloc(k2);
		if ( irq_line[nirq] == NULL ) break;
		snprintf(irq_line[nirq], k2, "%s\t%.*s\t%s", irq_name[nirq], atl, (CONST char *)at,
			( irq_want[nirq] > 0 ) ? "指定" : "自動");
		nm[nirq] = irq_line[nirq];
		nirq++;
	}
	lines_free(lines, nl);
	cpu_lines();
	if ( cur < 1 || cur > ncpu_shown ) cur = 1;
	ui_set_value(&ui, P_CPU_LIST, cur);
	ui_set_value(&ui, P_CPU_ROLE, cpu_role[cur - 1]);
	ui_off(&ui, P_CPU_ROLE, cur == 1);
	if ( nm != NULL ) ui_names(&ui, P_IRQ_LIST, nm, nirq);
	free((void *)nm);
	ui_set_value(&ui, P_IRQ_LIST, ( nirq > 0 ) ? 1 : 0);
	{
		INT	f[1];

		f[0] = ( nirq > 0 ) ? irq_want[0] : 0;
		ui_set_fields(&ui, P_IRQ_CPU, f, 1);
	}
	ui_off(&ui, P_IRQ_SET, nirq == 0);
	c = roles_text(ROLE_CHORE);
	r = roles_text(ROLE_RT);
	{
		char	s[96];

		snprintf(s, sizeof(s), "sysenv: processors %d chores ", ncpu_shown);
		DLOG(APP, (CONST UB *)s);
		DLOG(APP, (CONST UB *)( ( c != NULL ) ? c : "?" ));
		DLOG(APP, (CONST UB *)" real-time ");
		DLOG(APP, (CONST UB *)( ( r != NULL ) ? r : "?" ));
		snprintf(s, sizeof(s), " interrupts %d\n", nirq);
		DLOG(APP, (CONST UB *)s);
	}
	free(c);
	free(r);
}

EXPORT void cpu_chosen( void )
{
	INT	cur = ui_value(&ui, P_CPU_LIST);

	if ( cur < 1 || cur > ncpu_shown ) return;
	ui_set_value(&ui, P_CPU_ROLE, cpu_role[cur - 1]);
	ui_off(&ui, P_CPU_ROLE, cur == 1);
}

EXPORT void irq_chosen( void )
{
	INT	k = ui_value(&ui, P_IRQ_LIST) - 1, f[1];

	if ( k < 0 || k >= nirq ) return;
	f[0] = irq_want[k];
	ui_set_fields(&ui, P_IRQ_CPU, f, 1);
}

/* Whether the system object's roles are the lists c and r, as they were written */
LOCAL BOOL roles_taken( CONST char *c, CONST char *r )
{
	CONST UB	*v;
	INT		len = sys_rec(OB_SYS_INFO), vl;

	if ( c == NULL || r == NULL || len <= 0 ) return FALSE;
	if ( !cf_find(text, len, "CPU_CHORE", 0, &v, &vl) || vl != (INT)strlen(c) || memcmp(v, c, (size_t)vl) != 0 ) {
		return FALSE;
	}
	return (BOOL)( cf_find(text, len, "CPU_RT", 0, &v, &vl) && vl == (INT)strlen(r)
		       && memcmp(v, r, (size_t)vl) == 0 );
}

/* The role chosen for the processor chosen, kept in the machine's settings */
EXPORT void cpu_set( void )
{
	INT	cur = ui_value(&ui, P_CPU_LIST), role = ui_value(&ui, P_CPU_ROLE), i;
	char	*c, *r, s[48];
	ER	er;

	if ( cur < 2 || cur > ncpu_shown || role < ROLE_PLAIN || role > ROLE_RT ) return;
	cpu_role[cur - 1] = (UB)role;
	/* the lists as long as they need: a list cut short would lose a processor's role */
	c = roles_text(ROLE_CHORE);
	r = roles_text(ROLE_RT);
	er = ( c == NULL || r == NULL ) ? E_NOMEM : dev_put("CPU_CHORE", c);
	if ( er >= E_OK ) er = dev_put("CPU_RT", r);
	DLOG(APP, (CONST UB *)"sysenv: roles CPU_CHORE ");
	DLOG(APP, (CONST UB *)( ( c != NULL ) ? c : "?" ));
	DLOG(APP, (CONST UB *)" CPU_RT ");
	DLOG(APP, (CONST UB *)( ( r != NULL ) ? r : "?" ));
	snprintf(s, sizeof(s), " (%d)\n", (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_OACV ) {
		tell("機器の設定を変更する権限がありません。");
	} else if ( er < E_OK ) {
		tell("設定した内容が保存できません。");
	}
	/*
	 * The system takes the settings as it sees them written: the page is
	 * read again once the system object says the roles written (or after
	 * three seconds), so that the next change starts from them and not
	 * from the roles before
	 */
	for ( i = 0; er >= E_OK && i < 10; i++ ) {
		(void)tk_dly_tsk(300);
		if ( roles_taken(c, r) ) break;
	}
	free(c);
	free(r);
	fill_cpu();
}

/* The processor of the chosen device's interrupts, written into its object's attributes */
EXPORT void irq_set( void )
{
	INT	k = ui_value(&ui, P_IRQ_LIST) - 1, f[1] = { 0 };
	char	j[64], s[96];
	ID	key;
	ER	er;

	if ( k < 0 || k >= nirq ) return;
	(void)ui_fields(&ui, P_IRQ_CPU, f, 1);
	if ( f[0] < 0 ) f[0] = 0;
	snprintf(j, sizeof(j), "{\"irq\":{\"cpu\":%d}}", f[0]);
	key = ob_opn_obj(&irq_uuid[k], OB_OP_ATRRD | OB_OP_ATRWR);
	er = ( key < E_OK ) ? (ER)key : ob_set_atr(key, (CONST UB *)j, (SZ)strlen(j));
	if ( key >= E_OK ) ob_cls_obj(key);
	snprintf(s, sizeof(s), "sysenv: interrupts of %s to %d (%d)\n", irq_name[k], f[0], (INT)er);
	DLOG(APP, (CONST UB *)s);
	if ( er == E_OACV ) {
		tell("この装置の設定を変更する権限がありません。");
	} else if ( er == E_OBJ ) {
		tell("実時間のＣＰＵには装置の割込みを向けられません。");
	} else if ( er < E_OK ) {
		tell("そのＣＰＵには割込みを向けられません。");
	}
	fill_cpu();
	ui_set_value(&ui, P_IRQ_LIST, k + 1);
	irq_chosen();
}
