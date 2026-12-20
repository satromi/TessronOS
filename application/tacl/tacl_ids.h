/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	tacl_ids.h
 *	TACL: the fixed identities of its objects (docs/design/11-desktop.md
 *	11.35.2), plain text for C and C++ alike
 */

#ifndef __TACL_IDS_H__
#define __TACL_IDS_H__

/* The program object of tacl (etc/def), its applist id and kind of data */
#define TACL_PROG_UUID		"01a0d8c4-7ac1-7a01-8a01-7ac1a0000001"
#define TACL_APP_ID		"tacl"
#define TACL_DATA_KIND		"TACL"

/* The data box of the panels tacl asks with (etc/def) */
#define TACL_BOX_UUID		"01a0d8c4-7ac1-7a03-8a03-7ac1a0000003"
#define TACL_PN_ASK		1	/* a question: three lines, 〈はい〉〈いいえ〉 */
#define TACL_PN_TELL		2	/* a word: three lines, 〈了解〉 */
#define TACL_PN_LEAVE		3	/* the leave a script asks for: nine lines, 〈許可〉 first */
#define TACL_PN_LEAVE_NO	4	/* the same with 〈拒否〉 first (the network) */
#define TACL_ASK_LINES		9
#define TACL_B_ALLOW		11	/* 〈許可〉 of TACL_PN_LEAVE and TACL_PN_LEAVE_NO */
#define TACL_B_DENY		12
#define TACL_PN_STOP		5	/* a run once: the script's name (part 1), 〈中止〉 */
#define TACL_PB_STOP		11	/* its 〈中止〉 */
#define TACL_PN_ASK9		6	/* a question of more lines: nine, 〈はい〉〈いいえ〉 */
#define TACL_PN_TELL9		7	/* a word of more lines: nine, 〈了解〉 */
#define TACL_PN_TELL_LOG	8	/* a word of nine lines with 〈実行記録を開く〉 and 〈了解〉 */
#define TACL_PB_LOG		13	/* its 〈実行記録を開く〉: the log of runs opened */

/* What a script declares it uses (tessronos.tacl.needs of its object) */
#define TACL_NEED_READ		"read"		/* 読む: other windows' parts and content */
#define TACL_NEED_OPERATE	"operate"	/* 操作: parts worked, items of 〈機能〉 */
#define TACL_NEED_OBJECT	"object"	/* 実身: objects other than the paper written, made, deleted */
#define TACL_NEED_NETWORK	"network"	/* ネットワーク */
#define TACL_NEED_PERSON	"person"	/* 人に回す */
#define TACL_NEED_DEVICE	"device"	/* デバイス: a device object written */

#endif /* __TACL_IDS_H__ */
