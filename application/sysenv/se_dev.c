/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	se_dev.c
 *	システム環境設定: the pages of the devices opened from 〈機器情報〉: the network
 *	adapters, USB, Bluetooth, the disks, the video, the keyboard and the
 *	browser
 */

#include "sysenv_int.h"

LOCAL char	**usb_line = NULL;	/* a USB device's line each, whole */
LOCAL INT	nusb = 0;
LOCAL char	(*disk_line)[80] = NULL;

/*
 * 〈ネットワークアダプタ〉: the card the stack uses, as the system object's
 * record of the network says, and the adapters of the machine as their
 * device object says (netadp, OB_S_NET: one line each, with its link,
 * and the Wi-Fi's network and signal). The list's first row is 自動 (a
 * wired card whose link is up, else the Wi-Fi that is connected); the
 * row chosen in it (its lamp) is kept with [設定] as the machine's
 * setting NET_ADAPTER, the row set now is underlined, and ＊ marks the
 * adapter in use. The page is read again when the adapters' object
 * tells that they changed (a link up or down, another card used or
 * chosen, the Wi-Fi joined or left), and every second while it is
 * shown for the counts of the frames and the Wi-Fi's signal, measured
 * values that change all the time and are not told.
 */
#define NET_NTF_ADP	11		/* the id of the notices of the adapters' object */
#define NET_NTF_DEVS	12		/* and of the list of the devices, until that object is there */

LOCAL UB	*adp_text = NULL;	/* the adapters' record, whole */
EXPORT char	*adp_said = NULL;	/* as it was last shown */
/*
 * The list's rows, 自動 then every adapter the record has, each row and
 * its NET_ADAPTER ("" a row not to be set) as long as they are: made
 * anew from the record each time it changes (adp_rows)
 */
LOCAL char	**adp_line = NULL;
LOCAL char	**adp_id = NULL;
LOCAL INT	nadp_use = 0;		/* the rows */
EXPORT UD	net_at;			/* when the page is read again */
LOCAL TS_UUID	adp_u;			/* the adapters' object, once found */
EXPORT ID	adp_kn = 0;		/* opened for its notices */
EXPORT ID	adp_kdevs = 0;		/* the list of the devices, opened while it is not there */
EXPORT INT	net_now = -1;		/* the row last shown as set now, -1 none yet */
EXPORT INT	net_nadp = -1;		/* the adapters last told of on the console, -1 none yet */

/* The adapters' object found among the devices, into adp_u */
LOCAL BOOL adp_find( void )
{
	TS_UUID		*ids = NULL;
	INT		cnt, i;
	BOOL		found = FALSE;

	cnt = ui_lst_obj(OB_T_DEVICE, OB_S_NET, &ids);
	for ( i = 0; i < cnt && !found; i++ ) {
		UB	*nm = ui_obj_name(&ids[i]);

		if ( nm != NULL && strcmp((CONST char *)nm, "netadp") == 0 ) {
			adp_u = ids[i];
			found = TRUE;
		}
		free(nm);
	}
	free(ids);
	return found;
}

/*
 * The adapters' object watched: a change of its record told to the
 * window's channel, asked before the record is read so that nothing
 * that changes after the read goes untold. While it is not there, the
 * list of the devices is watched for it.
 */
LOCAL void adp_watch( void )
{
	CONST TS_UUID	devlist = OB_UUID_DEVLIST_INIT;
	T_OBNTF		req;

	if ( adp_kn > 0 ) return;
	memset(&req, 0, sizeof(req));
	if ( adp_find() ) {
		adp_kn = ob_opn_obj(&adp_u, OB_OP_ATRRD);
		req.events = OB_E_CHANGE | OB_E_DELETE;
		req.id = NET_NTF_ADP;
		if ( adp_kn > 0 && ob_ntf_evt(adp_kn, OB_REC_ANY, &req, ui.port) <= 0 ) {
			ob_cls_obj(adp_kn);
			adp_kn = 0;
		}
		if ( adp_kn > 0 && adp_kdevs > 0 ) {
			ob_cls_obj(adp_kdevs);
			adp_kdevs = 0;
		}
	} else if ( adp_kdevs <= 0 ) {
		adp_kdevs = ob_opn_obj(&devlist, OB_OP_ATRRD);
		req.events = OB_E_ATTACH;
		req.id = NET_NTF_DEVS;
		if ( adp_kdevs > 0 && ob_ntf_evt(adp_kdevs, OB_REC_ANY, &req, ui.port) <= 0 ) {
			ob_cls_obj(adp_kdevs);
			adp_kdevs = 0;
		}
		if ( adp_find() ) adp_watch();	/* it came before the list was watched */
	}
}

/* The adapters' object's record 1 into adp_text: its length, or 0 when there is none */
LOCAL INT adp_rec( void )
{
	UB	*b;
	INT	len;

	adp_watch();
	if ( adp_kn <= 0 ) return 0;
	len = ui_rec_all(&adp_u, OB_NET_STATE, 0, &b);
	if ( len <= 0 ) {
		free(b);
		return 0;
	}
	free(adp_text);
	adp_text = b;
	return len;
}

/* An SSID given in hexadecimal, as text (its bytes, the control characters left out) */
LOCAL void ssid_of( CONST char *hex, char *out, INT max )
{
	INT	n = 0, h, l;

	while ( hex[0] != 0 && hex[1] != 0 && n < max - 1 ) {
		h = ( hex[0] <= '9' ) ? hex[0] - '0' : ( hex[0] | 0x20 ) - 'a' + 10;
		l = ( hex[1] <= '9' ) ? hex[1] - '0' : ( hex[1] | 0x20 ) - 'a' + 10;
		if ( h < 0 || h > 15 || l < 0 || l > 15 ) break;
		if ( h * 16 + l >= 0x20 ) out[n++] = (char)( h * 16 + l );
		hex += 2;
	}
	out[n] = 0;
}

/* The rows let go */
LOCAL void adp_rows_free( void )
{
	INT	i;

	for ( i = 0; i < nadp_use; i++ ) {
		if ( adp_line != NULL ) free(adp_line[i]);
		if ( adp_id != NULL ) free(adp_id[i]);
	}
	free(adp_line);
	free(adp_id);
	adp_line = adp_id = NULL;
	nadp_use = 0;
}

/* The words one after another in a string of its own, as long as they make it; NULL without the memory */
LOCAL char *adp_cat( CONST char *a, CONST char *b, CONST char *c, CONST char *d, CONST char *e )
{
	CONST char	*w[5];
	size_t		n = 1, k = 0, l;
	INT		i;
	char		*s;

	w[0] = a; w[1] = b; w[2] = c; w[3] = d; w[4] = e;
	for ( i = 0; i < 5; i++ ) n += ( w[i] != NULL ) ? strlen(w[i]) : 0;
	s = (char *)malloc(n);
	if ( s == NULL ) return NULL;
	for ( i = 0; i < 5; i++ ) {
		if ( w[i] == NULL ) continue;
		l = strlen(w[i]);
		memcpy(s + k, w[i], l);
		k += l;
	}
	s[k] = 0;
	return s;
}

/*
 * The list's rows from the adapters' record of alen bytes (alen 0: no
 * record): 自動, then a row for every ADAPTER line, each line read whole.
 * *p_cur the row (from 1) of the adapter set now (SELECT). How many rows;
 * -1 without the memory for them, the rows let go.
 */
LOCAL INT adp_rows( CONST UB *text, INT alen, INT *p_cur )
{
	char		w[5][48], using[48], sel[48], wifi[CF_VAL_MAX], ss[40], sp[64], sg_l[96];
	CONST UB	*val;
	INT		vl, n, i, k, at, cnt = 0;

	adp_rows_free();
	*p_cur = 1;
	using[0] = sel[0] = wifi[0] = 0;
	if ( alen > 0 ) {
		(void)cf_get(text, alen, "USING", 0, using, sizeof(using));
		(void)cf_get(text, alen, "SELECT", 0, sel, sizeof(sel));
		(void)cf_get(text, alen, "WIFI", 0, wifi, sizeof(wifi));
		while ( cf_find(text, alen, "ADAPTER", cnt, &val, &vl) ) cnt++;
	}
	/* 自動, the adapters, or the row that says there are none */
	adp_line = (char **)calloc((size_t)( cnt + 2 ), sizeof(char *));
	adp_id = (char **)calloc((size_t)( cnt + 2 ), sizeof(char *));
	if ( adp_line == NULL || adp_id == NULL ) {
		adp_rows_free();
		return -1;
	}
	nadp_use = n = 1;
	adp_line[0] = adp_cat("　自動\t有線を優先", NULL, NULL, NULL, NULL);
	adp_id[0] = adp_cat("auto", NULL, NULL, NULL, NULL);
	if ( adp_line[0] == NULL || adp_id[0] == NULL ) {
		adp_rows_free();
		return -1;
	}
	for ( i = 0; i < cnt; i++ ) {
		BOOL		isw, up, wstart = FALSE, wfail = FALSE;
		CONST char	*link;
		char		*v, wst[16], *mid, *tail;

		(void)cf_find(text, alen, "ADAPTER", i, &val, &vl);
		v = (char *)malloc((size_t)vl + 1);
		if ( v == NULL ) {
			adp_rows_free();
			return -1;
		}
		memcpy(v, val, (size_t)vl);
		v[vl] = 0;
		/* the card's name, kind, link, speed and address: words bounded by what they are */
		for ( k = 0; k < 5; k++ ) {
			if ( !cf_word(v, k, w[k], sizeof(w[k])) ) w[k][0] = 0;
		}
		/* what is after the address is the adapter's name, whole */
		for ( k = 0, at = 0; k < 5 && v[at] != 0; k++ ) {
			while ( v[at] != 0 && v[at] != ' ' ) at++;
			while ( v[at] == ' ' ) at++;
		}
		isw = ( strcmp(w[1], "wifi") == 0 );
		up = ( strcmp(w[2], "up") == 0 );
		/* the Wi-Fi's card still starting, or not started: its address is not the card's yet */
		if ( isw && wifi[0] != 0 && cf_word(wifi, 0, wst, sizeof(wst)) ) {
			wstart = ( strcmp(wst, "starting") == 0 || strcmp(wst, "off") == 0 );
			wfail = ( strcmp(wst, "nofirmware") == 0 );
		}
		link = up ? "接続" : wstart ? "準備中" : wfail ? "起動の失敗" : "未接続";
		sp[0] = sg_l[0] = 0;
		if ( up && atoi(w[3]) > 0 ) snprintf(sp, sizeof(sp), " %sMb/s", w[3]);
		if ( isw && wifi[0] != 0 ) {
			char	st[16], sg[8], hx[72];

			if ( cf_word(wifi, 0, st, sizeof(st)) && strcmp(st, "connected") == 0
			  && cf_word(wifi, 1, sg, sizeof(sg)) && cf_word(wifi, 2, hx, sizeof(hx)) ) {
				ssid_of(hx, ss, sizeof(ss));
				snprintf(sg_l, sizeof(sg_l), "「%s」%sdBm", ss, sg);
			}
		}
		/* columns (the data box's cols): in use and kind, name, link, address */
		mid = adp_cat(( strcmp(w[0], using) == 0 ) ? "＊" : "　", isw ? "Ｗｉ－Ｆｉ\t" : "有線\t", v + at, "\t", link);
		tail = adp_cat(sp, sg_l, "\t", ( wstart || wfail ) ? "－" : w[4], NULL);
		adp_line[n] = ( mid != NULL && tail != NULL ) ? adp_cat(mid, tail, NULL, NULL, NULL) : NULL;
		adp_id[n] = adp_cat(w[0], NULL, NULL, NULL, NULL);
		free(mid);
		free(tail);
		free(v);
		nadp_use = n + 1;
		if ( adp_line[n] == NULL || adp_id[n] == NULL ) {
			adp_rows_free();
			return -1;
		}
		if ( strcmp(w[0], sel) == 0 ) *p_cur = n + 1;
		n++;
	}
	if ( n == 1 ) {
		nadp_use = n = 2;
		adp_line[1] = adp_cat("（アダプタの情報がありません）", NULL, NULL, NULL, NULL);
		adp_id[1] = adp_cat("", NULL, NULL, NULL, NULL);
		if ( adp_line[1] == NULL || adp_id[1] == NULL ) {
			adp_rows_free();
			return -1;
		}
	}
	return n;
}

EXPORT void fill_net( void )
{
	char	v[CF_VAL_MAX], s[CF_VAL_MAX * 2], *keep = NULL;
	INT	len = sys_rec(OB_SYS_NET), alen, n, k, cur = 1, was, pick;

	val_of(len, "ADAPTER", v, sizeof(v));
	ui_set_text(&ui, P_NET_1, v);
	val_of(len, "MAC", v, sizeof(v));
	ui_set_text(&ui, ( P_NET_1 + 1 ), v);
	val_of(len, "LINK", v, sizeof(v));
	ui_set_text(&ui, ( P_NET_1 + 2 ), strcmp(v, "up") == 0 ? "接続" : strcmp(v, "down") == 0 ? "未接続" : v);
	val_of(len, "IFUP", v, sizeof(v));
	if ( strcmp(v, "down") == 0 ) ui_set_text(&ui, ( P_NET_1 + 2 ), "インタフェースは停止中");	/* taken down by ip, ifconfig */
	val_of(len, "ADDRESS", v, sizeof(v));
	ui_set_text(&ui, ( P_NET_1 + 3 ), v);
	val_of(len, "DHCP", v, sizeof(v));
	ui_set_text(&ui, ( P_NET_1 + 4 ), strcmp(v, "on") == 0 ? "使用する" : "使用しない");
	val_of(len, "SENT", v, sizeof(v));
	snprintf(s, sizeof(s), "送信 %s／受信 ", v);
	val_of(len, "RECEIVED", v, sizeof(v));
	strncat(s, v, sizeof(s) - strlen(s) - 1);
	strncat(s, " フレーム", sizeof(s) - strlen(s) - 1);
	ui_set_text(&ui, ( P_NET_1 + 5 ), s);

	alen = adp_rec();
	if ( alen > 0 && adp_said != NULL && (INT)strlen(adp_said) == alen && memcmp(adp_said, adp_text, alen) == 0 ) {
		return;			/* the adapters are as they were shown */
	}
	free(adp_said);
	adp_said = (char *)malloc((size_t)alen + 1);
	if ( adp_said != NULL ) {
		if ( alen > 0 ) memcpy(adp_said, adp_text, (size_t)alen);
		adp_said[alen] = 0;
	}
	/* the adapter of the row chosen now, to be chosen again where its row is after this */
	was = ui_value(&ui, P_NET_LIST);
	if ( was > 0 && was <= nadp_use && adp_id != NULL ) keep = adp_cat(adp_id[was - 1], NULL, NULL, NULL, NULL);
	n = adp_rows(adp_text, alen, &cur);
	if ( n < 0 ) {
		CONST char	*none = "（メモリが足りないため、アダプタを表示できません）";

		free(keep);
		free(adp_said);
		adp_said = NULL;		/* made again the next time the page is read */
		DLOG(APP, (CONST UB *)"sysenv: adapters: no memory\n");
		ui_names(&ui, P_NET_LIST, &none, 1);
		return;
	}
	k = ( adp_id[1][0] != 0 ) ? n - 1 : 0;	/* the adapters listed */
	if ( k != net_nadp ) {
		char	m[48];

		snprintf(m, sizeof(m), "sysenv: adapters %d\n", k);
		DLOG(APP, (CONST UB *)m);
		net_nadp = k;
	}
	/* the names written again do nothing to the row chosen (the part keeps its number) */
	ui_names(&ui, P_NET_LIST, (CONST char *const *)adp_line, n);
	/*
	 * the row chosen and the one set now written only when they are other
	 * than the part holds: the adapters' record changes every second while
	 * a Wi-Fi network is joined (its signal), and writing them then would
	 * take back a row the person has just chosen. A row chosen stays with
	 * its adapter when the rows move; none chosen, or its adapter gone,
	 * the row set now is chosen.
	 */
	pick = 0;
	for ( k = 0; keep != NULL && keep[0] != 0 && k < n; k++ ) {
		if ( strcmp(adp_id[k], keep) == 0 ) {
			pick = k + 1;
			break;
		}
	}
	free(keep);
	if ( pick == 0 ) pick = cur;
	if ( pick != was || cur != net_now ) {
		ui_set_now(&ui, P_NET_LIST, pick, cur);
		net_now = cur;
	}
}

/* The adapter of the row chosen, kept as the machine's setting NET_ADAPTER; the system takes it at once */
EXPORT void net_set( void )
{
	INT	k = ui_value(&ui, P_NET_LIST) - 1;
	char	m[64];
	ER	er;

	if ( k < 0 || k >= nadp_use || adp_id == NULL || adp_id[k][0] == 0 ) return;
	er = dev_put("NET_ADAPTER", adp_id[k]);
	snprintf(m, sizeof(m), "sysenv: adapter %s: %d\n", adp_id[k], (INT)er);
	DLOG(APP, (CONST UB *)m);
	if ( er < E_OK ) {
		tell("設定した内容が保存できません。");
		return;
	}
	/* the system takes it as it reads the settings again: the adapters' object tells it then */
	if ( adp_said != NULL ) adp_said[0] = 0;
	fill_net();
}

/* A notice of the adapters' object or of the list of the devices: TRUE when it was one */
EXPORT BOOL adp_told( CONST T_OBNTM *m )
{
	if ( m->id == NET_NTF_DEVS ) {
		adp_watch();
	} else if ( m->id == NET_NTF_ADP ) {
		if ( m->event == OB_E_DELETE ) {
			ob_cls_obj(adp_kn);
			adp_kn = 0;
			adp_watch();
		}
	} else {
		return FALSE;
	}
	if ( ui_sheet(&ui) == S_D_NET ) fill_net();
	return TRUE;
}

EXPORT void fill_usb( void )
{
	CONST char *none = "（接続された機器はありません）";
	INT	len = sys_rec(OB_SYS_USB);

	/* every device's line whole, however many there are */
	lines_free(usb_line, nusb);
	nusb = ( len > 0 ) ? lines_of(text, len, "DEVICE", &usb_line) : 0;
	if ( nusb == 0 ) {
		ui_names(&ui, P_USB_LIST, &none, 1);
	} else {
		ui_names(&ui, P_USB_LIST, (CONST char *const *)usb_line, nusb);
	}
	ui_set_value(&ui, P_USB_LIST, 0);
}

/*
 * Bluetooth: the devices paired and those a search found, from its device
 * object; with no adapter, a line that says so and buttons that do nothing
 */
LOCAL UB	*bt_rec = NULL;		/* the record OB_BT_LIST, read whole: its lines one after the other */
LOCAL INT	bt_len = 0;
LOCAL INT	nbt = 0;
#define BT_START_MS	3000		/* how long a search asked for may take to show it has begun */
EXPORT BOOL	bt_seek;		/* a search is going, or was just asked for, or a connection is being set up */
EXPORT UD	bt_at, bt_asked;

/*
 * The line of the list at byte at of the record, NULL past its end or
 * where a line is not well formed: its size as its name makes it, and
 * all of it in the record.
 */
LOCAL CONST T_BTLINE *bt_line_at( INT at )
{
	CONST T_BTLINE	*l;

	if ( bt_rec == NULL || at < 0 || at + BT_LINE_HEAD > bt_len ) return NULL;
	l = (CONST T_BTLINE *)( bt_rec + at );
	if ( l->size != BT_LINE_SIZE(l->namelen) || at + l->size > bt_len ) return NULL;
	return l;
}

/* The v-th line of the list, NULL none */
LOCAL CONST T_BTLINE *bt_line( INT v )
{
	CONST T_BTLINE	*l;
	INT		at = 0, i;

	for ( i = 0; ( l = bt_line_at(at) ) != NULL; i++ ) {
		if ( i == v ) return l;
		at += l->size;
	}
	return NULL;
}

EXPORT void fill_bt( void )
{
	static char	*text = NULL;
	static CONST char **p = NULL;
	CONST char	*none = "（機器はありません。〈探す〉で探します）", *noadp = "（Bluetoothのアダプタがありません）";
	CONST T_BTLINE	*l;
	TS_UUID		u;
	SZ		asz = 0;
	ID		k;
	INT		i, at, tl, len;

	nbt = 0;
	bt_seek = FALSE;
	(void)ui_uuid(BT_DEV_UUID, &u);
	k = ob_opn_obj(&u, OB_OP_READ);
	if ( k <= 0 ) {
		ui_names(&ui, P_BT_LIST, &noadp, 1);
		ui_set_value(&ui, P_BT_LIST, 0);
		return;
	}
	{
		T_BTSTATE	st;
		CONST char	*why = NULL;
		static char	line[128];

		memset(&st, 0, sizeof(st));
		st.state = BT_ST_READY;
		(void)ob_rea_rec(k, OB_BT_STATE, 0, &st, sizeof(st), &asz);
		bt_seek = ( st.scanning != 0 || ui_now() < bt_asked + BT_START_MS );
		if ( st.state == BT_ST_STARTING ) why = "（Bluetoothのアダプタを準備しています）";
		if ( st.state == BT_ST_NOFIRMWARE || st.state == BT_ST_FWFAILED ) {
			snprintf(line, sizeof(line), "（アダプタはありますが、ファームウェア%s%sので使えません）",
				 (CONST char *)st.file, ( st.state == BT_ST_NOFIRMWARE ) ? "がシステムにない" : "を読み込めなかった");
			why = line;
		}
		if ( st.state == BT_ST_NOANSWER ) why = "（アダプタはありますが、応答がないので使えません。ファームウェアが読み込まれていないのかもしれません）";
		if ( why != NULL ) {
			ob_cls_obj(k);
			ui_names(&ui, P_BT_LIST, &why, 1);
			ui_set_value(&ui, P_BT_LIST, 0);
			return;
		}
	}
	ob_cls_obj(k);
	/* the lines, all of them, each as long as its name */
	if ( bt_rec != NULL ) free(bt_rec);
	bt_rec = NULL;
	bt_len = 0;
	len = ui_rec_all(&u, OB_BT_LIST, 0, &bt_rec);
	if ( len > 0 && bt_rec != NULL ) bt_len = len;
	for ( at = 0, tl = 0; ( l = bt_line_at(at) ) != NULL; at += l->size ) {
		nbt++;
		tl += 256 + l->namelen;		/* the words of the state, the way, the address and the note, and the name */
	}
	if ( text != NULL ) free(text);
	if ( p != NULL ) free(p);
	text = NULL;
	p = NULL;
	if ( nbt > 0 ) {
		text = (char *)malloc((size_t)tl + 1);
		p = (CONST char **)malloc(sizeof(*p) * (size_t)nbt);
		if ( text == NULL || p == NULL ) nbt = 0;
	}
	for ( i = 0, at = 0, tl = 0; i < nbt && ( l = bt_line_at(at) ) != NULL; i++, at += l->size ) {
		/* 接続中 only for a device in use: a link still being set up, or one let go, is not one */
		CONST char	*st = ( l->use == BT_USE_SOUND ) ? "接続中（音声）" : ( l->use == BT_USE_INPUT ) ? "接続中（入力）"
				    : ( l->use == BT_USE_SETUP ) ? "接続処理中" : l->paired ? "登録済" : "未登録";
		CONST char	*by = ( l->bearer == ( BT_BEARER_LE | BT_BEARER_BREDR ) ) ? "LE・BR/EDR"
				    : ( l->bearer == BT_BEARER_LE ) ? "LE" : ( l->bearer == BT_BEARER_BREDR ) ? "BR/EDR" : "";
		CONST char	*note = ( l->note == BT_NOTE_LEA ) ? "（LE Audioはこのアダプタでは使えません。BR/EDRの側を選んでください）"
				      : ( l->note == BT_NOTE_BREDR ) ? "（LE Audioはこのアダプタでは使えないので、BR/EDRでつなぎます）"
				      : ( l->note == BT_NOTE_NOUSE ) ? "（この機械で使える機能がありません）" : "";
		CONST char	*name = ( l->namelen > 0 ) ? (CONST char *)l + BT_LINE_HEAD : "（名前なし）";
		INT		room = 256 + l->namelen, n;

		n = snprintf(text + tl, (size_t)room + 1, "%s  %s%s%02X:%02X:%02X:%02X:%02X:%02X  %s%s", st, by, by[0] != 0 ? "  " : "",
			     l->addr[5], l->addr[4], l->addr[3], l->addr[2], l->addr[1], l->addr[0], name, note);
		p[i] = text + tl;
		tl += ( n < 0 ) ? 0 : ( n > room ) ? room : n;
		text[tl++] = 0;
		if ( l->use == BT_USE_SETUP ) bt_seek = TRUE;	/* read again until it is set up or let go */
	}
	nbt = i;
	if ( nbt == 0 ) {
		ui_names(&ui, P_BT_LIST, &none, 1);
	} else {
		ui_names(&ui, P_BT_LIST, p, nbt);
	}
}

/* A command for the one chosen in the list, or for no one */
EXPORT void bt_cmd( UINT op )
{
	T_BTCMD	m;
	TS_UUID	u;
	SZ	asz = 0;
	ID	k;
	INT	v = ui_value(&ui, P_BT_LIST) - 1;

	memset(&m, 0, sizeof(m));
	m.op = op;
	if ( op != BT_C_SCAN ) {
		CONST T_BTLINE	*l = ( v >= 0 && v < nbt ) ? bt_line(v) : NULL;

		if ( l == NULL ) return;
		memcpy(m.addr, l->addr, 6);
	}
	(void)ui_uuid(BT_DEV_UUID, &u);
	k = ob_opn_obj(&u, OB_OP_WRITE);
	if ( k <= 0 ) return;
	(void)ob_wri_rec(k, OB_BT_CMD, 0, &m, sizeof(m), &asz);
	ob_cls_obj(k);
}

/* The disks: the device objects that are disks, their size and where they are mounted */
EXPORT void fill_disks( void )
{
	CONST char **nm;
	TS_UUID	*ids = NULL;
	INT	cnt, i, n = 0;

	/* every disk and partition there is, however many */
	cnt = ui_lst_obj(OB_T_DEVICE, OB_S_DISK, &ids);
	if ( cnt < 0 ) cnt = 0;
	free(disk_line);
	disk_line = malloc(sizeof(*disk_line) * (size_t)( ( cnt > 0 ) ? cnt : 1 ));
	nm = (CONST char **)malloc(sizeof(char *) * (size_t)( ( cnt > 0 ) ? cnt : 1 ));
	if ( disk_line == NULL || nm == NULL ) cnt = 0;
	for ( i = 0; i < cnt; i++ ) {
		T_OBREF	r;
		T_OBREC	rec[2];
		INT	nr = 0;
		ID	key;
		UD	size = 0;
		SZ	asz = 0;
		static UB meta[2048];
		char	where[64] = "";

		if ( ob_ref_obj(&ids[i], &r) < E_OK ) continue;
		key = ob_opn_obj(&ids[i], OB_OP_ATRRD);
		if ( key > 0 ) {
			if ( ob_lst_rec(key, rec, 2, &nr) >= E_OK && nr > 1 ) size = rec[1].size;
			if ( ob_get_atr(key, meta, sizeof(meta) - 1, &asz) >= E_OK ) {
				CONST char *m;

				meta[asz] = 0;
				m = strstr((CONST char *)meta, "\"path\":\"");
				if ( m != NULL ) {
					INT	k;

					m += 8;
					for ( k = 0; m[k] != 0 && m[k] != '"' && k < 63; k++ ) where[k] = m[k];
					where[k] = 0;
				}
			}
			ob_cls_obj(key);
		}
		{
			UB	*dn = ui_obj_name(&ids[i]);	/* a T-Kernel device's name */

			snprintf(disk_line[n], sizeof(disk_line[n]), "%s\t%d MB\t%s", ( dn != NULL ) ? (CONST char *)dn : "",
				 (INT)( size >> 20 ), where);
			free(dn);
		}
		nm[n] = disk_line[n];
		n++;
	}
	if ( nm != NULL ) ui_names(&ui, P_DISK_LIST, nm, n);
	ui_set_value(&ui, P_DISK_LIST, 0);
	free((void *)nm);
	free(ids);
}

EXPORT void fill_video( void )
{
	char	v[CF_VAL_MAX];
	INT	len = disp_rec();

	val_of(len, "SIZE", v, sizeof(v));
	ui_set_text(&ui, P_VID_1, v);
	val_of(len, "BPP", v, sizeof(v));
	strncat(v, " ビット／画素（１６７７万色）", sizeof(v) - strlen(v) - 1);
	ui_set_text(&ui, ( P_VID_1 + 1 ), v);
	val_of(len, "DRIVER", v, sizeof(v));
	ui_set_text(&ui, ( P_VID_1 + 2 ), v);
}

EXPORT void fill_kbd( void )
{
	char	v[CF_VAL_MAX];

	ui_set_now(&ui, P_KBD_TYPE, ( dev_get("KBTYPE", v, sizeof(v)) && cf_num(v, 0x41) == 0x40 ) ? 2 : 1,
		   ( wm_look(LK_KBD_US) != 0 ) ? 2 : 1);
	ui_set_value(&ui, P_KBD_MODE, ( dev_get("KBMODE", v, sizeof(v)) && ( cf_num(v, 1) & 3 ) == 0 ) ? 1 : 2);
}

EXPORT void kbd_set( void )
{
	char	v[8];

	snprintf(v, sizeof(v), "0x%02x", ( ui_value(&ui, P_KBD_TYPE) == 2 ) ? 0x40 : 0x41);
	if ( dev_put("KBTYPE", v) < E_OK ) {
		tell("設定した内容が保存できません。");
		return;
	}
	snprintf(v, sizeof(v), "%d", ( ui_value(&ui, P_KBD_MODE) == 1 ) ? 0 : 1);
	(void)dev_put("KBMODE", v);
	devs_show();
}

/*
 * 〈ブラウザ〉: how many renderers (page processes) the browser keeps at
 * once. The machine's settings' BROWSER_RENDERERS says (0 or no line:
 * the memory says); the browser reads the line each time it needs the
 * limit, so a change is used from the next renderer on. The number is
 * kept between 2 and what the memory allows (brlimit.h).
 */
LOCAL long memory_mb( void )
{
	INT	len = sys_rec(OB_SYS_INFO);
	char	v[24];

	return ( len > 0 && cf_get(text, len, "MEMORY_MB", 0, v, sizeof(v)) ) ? (long)cf_num(v, 1024) : 1024L;
}

EXPORT void fill_browser( void )
{
	char	v[24], s[96];
	long	mb = memory_mb();
	INT	want = 0, f[1], lim;

	if ( dev_get(TS_BR_RENDERERS_KEY, v, sizeof(v)) ) want = cf_num(v, 0);
	if ( want < 0 ) want = 0;
	lim = ts_br_renderers_of(mb, want);
	ui_set_value(&ui, P_BR_AUTO, want == 0);
	f[0] = ( want > 0 ) ? lim : ts_br_renderers_auto(mb);
	ui_set_fields(&ui, P_BR_NUM, f, 1);
	ui_off(&ui, P_BR_NUM, want == 0);
	snprintf(s, sizeof(s), "%d個（メモリ %ldMB、自動は%d個、最大%d個）", lim, mb,
		 ts_br_renderers_auto(mb), ts_br_renderers_max(mb));
	ui_set_text(&ui, P_BR_NOW, s);
	snprintf(s, sizeof(s), "sysenv: browser renderers %d (set %d, memory %ld MB)\n", lim, want, mb);
	DLOG(APP, (CONST UB *)s);
}

EXPORT void browser_set( void )
{
	INT	f[1] = { 0 }, want = 0, max = ts_br_renderers_max(memory_mb());
	char	v[16];
	ER	er;

	if ( ui_value(&ui, P_BR_AUTO) == 0 ) {
		(void)ui_fields(&ui, P_BR_NUM, f, 1);
		want = f[0];
		if ( want < TS_BR_RENDERERS_MIN ) want = TS_BR_RENDERERS_MIN;
		if ( want > max ) want = max;
	}
	snprintf(v, sizeof(v), "%d", want);
	er = dev_put(TS_BR_RENDERERS_KEY, v);
	if ( er == E_OACV ) {
		tell("機器の設定を変更する権限がありません。");
	} else if ( er < E_OK ) {
		tell("設定した内容が保存できません。");
	}
	{
		char	s[64];

		snprintf(s, sizeof(s), "sysenv: browser BROWSER_RENDERERS %d (%d)\n", want, (INT)er);
		DLOG(APP, (CONST UB *)s);
	}
	fill_browser();
}

/*
 * Started with "selftest" instead of an object (the kernel's test, group
 * applim): the rows of 〈ネットワークアダプタ〉 made from a record of
 * the test's own with more adapters than any machine has now and a name
 * longer than a line of the settings, without a window. 0 when every row
 * is there whole.
 */
#define ST_ADP		40		/* the adapters of the record */
#define ST_NAME		300		/* bytes of the name of the last one */

LOCAL INT st_fail = 0;

LOCAL void st_check( BOOL ok, CONST char *what )
{
	char	s[160];

	if ( ok ) return;
	st_fail++;
	snprintf(s, sizeof(s), "sysenv: selftest failed: %s\n", what);
	DLOG(APP, (CONST UB *)s);
}

EXPORT INT selftest( void )
{
	char	*t, *name, want[24], s[96];
	size_t	room = (size_t)ST_ADP * 96 + ST_NAME + 256;
	INT	i, n, cur = 0, at = 0;

	t = (char *)malloc(room);
	name = (char *)malloc(ST_NAME + 1);
	if ( t == NULL || name == NULL ) {
		DLOG(APP, (CONST UB *)"sysenv: selftest: no memory\n");
		return 1;
	}
	for ( i = 0; i < ST_NAME; i++ ) name[i] = (char)( 'a' + i % 26 );
	name[ST_NAME] = 0;
	at += snprintf(t + at, room - at, "SELECT c%d\nUSING c%d\n", ST_ADP - 2, ST_ADP - 1);
	for ( i = 0; i < ST_ADP; i++ ) {
		at += snprintf(t + at, room - at, "ADAPTER c%d wired %s 1000 02:00:00:00:00:%02x %s%d\n", i,
			       ( i % 2 == 0 ) ? "up" : "down", i, ( i == ST_ADP - 1 ) ? name : "card ", i);
	}
	n = adp_rows((CONST UB *)t, at, &cur);
	snprintf(s, sizeof(s), "sysenv: selftest adapters: %d rows, row %d set now\n", n, cur);
	DLOG(APP, (CONST UB *)s);
	st_check(n == ST_ADP + 1, "a row for every adapter and 自動");
	st_check(cur == ST_ADP - 1 + 1, "the row of the adapter set now (SELECT)");
	for ( i = 0; n == ST_ADP + 1 && i < ST_ADP; i++ ) {
		snprintf(want, sizeof(want), "c%d", i);
		if ( strcmp(adp_id[i + 1], want) != 0 ) {
			st_check(FALSE, "the adapters in the record's order");
			break;
		}
	}
	if ( n == ST_ADP + 1 ) {
		CONST char	*l = adp_line[ST_ADP];

		st_check(strcmp(adp_id[0], "auto") == 0, "自動 first");
		st_check(strstr(l, name) != NULL, "the long name whole");
		st_check(strncmp(l, "＊", strlen("＊")) == 0, "the adapter in use marked");
		st_check(strstr(adp_line[1], "1000Mb/s") != NULL, "the speed of a link that is up");
		st_check(strstr(l, "02:00:00:00:00:27") != NULL, "the address after the long name");
	}
	/* no record: 自動 and the row that says there is nothing */
	n = adp_rows(NULL, 0, &cur);
	st_check(n == 2 && adp_id[1][0] == 0, "no adapters");
	adp_rows_free();
	free(t);
	free(name);
	snprintf(s, sizeof(s), "sysenv: selftest %s (%d failed)\n", ( st_fail == 0 ) ? "ok" : "failed", st_fail);
	DLOG(APP, (CONST UB *)s);
	return ( st_fail == 0 ) ? 0 : 1;
}
