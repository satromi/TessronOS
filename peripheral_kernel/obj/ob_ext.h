/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ob_ext.h
 *	What the object layer gives the layers above it inside the kernel,
 *	beside the calls of ts/ob.h, ts/obrec.h and ts/conf.h. The desktop
 *	reads this and never obj.h, which is between the managers. obj.h
 *	reads it, so each is declared once.
 */

#ifndef __OB_EXT_H__
#define __OB_EXT_H__

#include <ts/ob.h>

/* obname.c: the credentials process pid works with */
IMPORT CONST T_OBCRD *knl_ob_crd_of( ID pid );

/* obuser.c: the credentials a user's password opens, checked */
IMPORT ER   knl_ob_login_check( CONST TS_UUID *user, CONST UB *password, T_OBCRD *crd );

/* obfile.c: on this machine's system volume */
IMPORT BOOL knl_obfile_on_sys( CONST TS_UUID *uuid );

/* obprot.c */
IMPORT BOOL knl_ob_uuid_zero( CONST TS_UUID *u );

/* obsys.c: what does what the system object's power record asks: ER fn( INT how ), 0 off, 1 restart */
IMPORT void knl_obsys_power( FP fn );

/*
 * obhash.c: the SHA-256 of a record of the object a key of the kernel's
 * opens, read a piece at a time however long it is (the system's
 * package, dtsysup.c): E_OK and the hash in out, or what reading
 * answered.
 */
#define OB_SHA256_LEN	32
IMPORT ER   knl_ob_rec_sha256( ID key, INT recno, UB out[OB_SHA256_LEN] );

/*
 * objson.c: JSON text in a buffer changed in place, the rest of it kept
 * byte for byte: a member set, found by the names on the way to it, set
 * so, and taken out with its comma (the new length, len when it was not
 * there, or -1)
 */
IMPORT INT  knl_oj_set( UB *j, INT len, INT max, INT obj, CONST char *key,
			CONST UB *val, INT vlen );
IMPORT INT  knl_oj_path( CONST UB *j, INT len, CONST char *k1, CONST char *k2 );
IMPORT INT  knl_oj_set_path( UB *j, INT len, INT max, CONST char *k1,
			     CONST char *k2, CONST UB *val, INT vlen );
IMPORT INT  knl_oj_drop( UB *j, INT len, INT obj, CONST char *key );

#endif /* __OB_EXT_H__ */
