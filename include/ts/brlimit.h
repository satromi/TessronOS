/*
 *----------------------------------------------------------------------
 *    TessronOS
 *    Copyright (C) 2026 satromi
 *
 *    This software is distributed under the MIT License (LICENSE).
 *----------------------------------------------------------------------
 */

/*
 *	brlimit.h
 *	The most renderers (the page processes) the browser keeps at once:
 *	what the machine's settings (the line BROWSER_RENDERERS) and the
 *	machine's memory make of it. The system environment settings write
 *	the line and the browser reads it, so both take the number from here.
 */

#ifndef	__TS_BRLIMIT_H__
#define	__TS_BRLIMIT_H__

/* The machine's settings' line: the number wanted, 0 (or no line) for the memory to say */
#define TS_BR_RENDERERS_KEY	"BROWSER_RENDERERS"

#define TS_BR_RENDERERS_MIN	2		/* the one showing a page and the one ready */
#define TS_BR_RENDERERS_CAP	32

/* Memory says (0 wanted): 3 at 4GB, 6 at 8GB, in proportion between and beyond, 2 at least */
static inline int ts_br_renderers_auto( long mb )
{
	long	n = ( mb * 3 + 2048 ) / 4096;

	return ( n < TS_BR_RENDERERS_MIN ) ? TS_BR_RENDERERS_MIN : (int)n;
}

/* The most a person may ask for: one for each 512MB of memory, 2 at least, 32 at most */
static inline int ts_br_renderers_max( long mb )
{
	long	n = mb / 512;

	if ( n > TS_BR_RENDERERS_CAP ) n = TS_BR_RENDERERS_CAP;
	return ( n < TS_BR_RENDERERS_MIN ) ? TS_BR_RENDERERS_MIN : (int)n;
}

/* The limit for the number wanted (0 for memory to say), kept between 2 and what the memory allows */
static inline int ts_br_renderers_of( long mb, int want )
{
	int	max = ts_br_renderers_max(mb);

	if ( want <= 0 ) return ts_br_renderers_auto(mb);
	if ( want < TS_BR_RENDERERS_MIN ) return TS_BR_RENDERERS_MIN;
	return ( want > max ) ? max : want;
}

#endif	/* __TS_BRLIMIT_H__ */
