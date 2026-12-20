/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	sr_stub.c
 *	画面読み上げ, when the system was built without speech synthesis
 *	(docs/design/06-device.md 6.5.9): the program is linked with
 *	lib/libtts, which is built outside the repository by
 *	tools/tts/build.sh, with make TTS=1. This program stands in the
 *	program object's record 1 otherwise and only says so, on the message
 *	line and the console.
 */

#include <tk/typedef.h>
#include <ts/uapp.h>
#include <ts/wm.h>
#define DLOG_PRINTF(s)	tm_putstring((CONST UB *)(s))
#include <ts/dlog.h>

int main( void )
{
	(void)wm_msg_put("画面読み上げはこのシステムに入っていません(make TTS=1 で作ります)");
	DLOG(APP, (CONST UB *)"screenreader: not built in this system (make TTS=1)\n");
	return 0;
}
