/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	wps_int.h
 *	wpasupp: what its files give one another
 */

#ifndef __WPS_INT_H__
#define __WPS_INT_H__

/* wps_serve.c: a CALL (n bytes at in) answered into out: the answer's length */
int	wps_serve( const unsigned char *in, int n, unsigned char *out );

/* wps_main.c: a CB handed to the kernel and its CBRET read back (its length; -1: none) */
int	wps_p_xchg( unsigned char *buf, int len );

/* wps_libc.c: the C library made ready, before anything else is called */
void	wps_libc_init( void );

#endif /* __WPS_INT_H__ */
