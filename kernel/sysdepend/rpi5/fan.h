/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	fan.h
 *	The fan of the Raspberry Pi 5 (fan.c)
 */

#ifndef __FAN_H__
#define __FAN_H__

IMPORT ER   knl_fan_state( INT *p_level, INT *p_speed, BOOL *p_pwm );

#endif /* __FAN_H__ */
