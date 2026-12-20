/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	disp_rpi5.c
 *	Screen of the Raspberry Pi 5, and of the Raspberry Pi 4 family, whose
 *	firmware hands over its screen the same way (design 16.5.1).
 *
 *	The display pipeline belongs to the VideoCore firmware. This kernel
 *	does not drive it; it is handed a buffer in memory that the firmware
 *	scans out, and learns where it is in one of two ways:
 *
 *	- the device tree. When the firmware brought a screen up before
 *	  starting the kernel, it describes it in a node compatible with
 *	  "simple-framebuffer" (address, size, stride, format). Taking it
 *	  as it stands changes nothing on the screen and needs no call.
 *	- the property interface of the firmware's mailbox. The kernel asks
 *	  for a size, a depth, a pixel order and whether the top byte is
 *	  read as opacity, and is told where the buffer went and its pitch.
 *
 *	The node is taken first when it is four bytes a pixel and no larger
 *	than CNF_DISP_MAX_W x CNF_DISP_MAX_H: it is what the firmware is
 *	showing already, and its format string says which byte is which,
 *	where the mailbox's pixel order is a number whose sense has to be
 *	taken on trust. Otherwise the mailbox is asked, for the display's
 *	size scaled down to that limit, and a node of two bytes a pixel or
 *	of a larger size is the fallback. With neither there is no screen,
 *	and everything else carries on without one.
 *
 *	The buffer lies in memory the page allocator does not hand out: the
 *	node's range is reserved from the start (pfalloc.c), and a buffer
 *	the mailbox names inside memory in use is refused rather than
 *	written over. It is mapped Normal Non-cacheable (design 16.5.2): the
 *	firmware reads it without looking at this processor's caches, and
 *	nothing here reads it back.
 *
 *	Two pages (the Raspberry Pi 5, CNF_DISP_FLIP). The firmware's buffer
 *	can be asked for twice as tall as the screen (its virtual size) and
 *	told from which row to show it (its virtual offset), so the screen
 *	can be switched between two pages (disp.c). The node's buffer is one
 *	page, so the mailbox is asked for a buffer of two at the node's size
 *	and the node's is left. The firmware is asked first without giving a
 *	buffer, but its answer is only written out: some firmware answers
 *	that test with the size it holds now, and only the buffer it gives
 *	says how many pages it will hold. The firmware is then made
 *	to show the second page and the first again, each read back from
 *	it, and its wait for the next vertical blank is called a few times
 *	and timed: the waits are used only when they come a refresh apart.
 *	A buffer that cannot be used sends the screen back to the node's,
 *	which the firmware may by then no longer show; make DISP_FLIP=0
 *	leaves the node as it is. The Raspberry Pi 4 keeps one page.
 *
 *	Not yet verified on hardware (HW-15, HW-17).
 */

#include <sys/machine.h>

#ifdef RPI_VCFW

#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <tk/smem.h>
#include <ts/disp.h>
#include <ts/time.h>
#include "sysdepend/sysdepend.h"
#include "sysman/pfalloc.h"
#include <ts/board.h>
#include "disp_hw.h"
#include "edid.h"
#include <ts/dlog.h>

#define TAG_ALLOCATE_BUFFER	0x00040001U
#define TAG_GET_PHYSICAL_WH	0x00040003U
#define TAG_GET_PITCH		0x00040008U
#define TAG_GET_VIRTUAL_OFFSET	0x00040009U
#define TAG_TEST_VIRTUAL_WH	0x00044004U
#define TAG_SET_PHYSICAL_WH	0x00048003U
#define TAG_SET_VIRTUAL_WH	0x00048004U
#define TAG_SET_DEPTH		0x00048005U
#define TAG_SET_PIXEL_ORDER	0x00048006U
#define TAG_SET_ALPHA_MODE	0x00048007U
#define TAG_SET_VIRTUAL_OFFSET	0x00048009U
#define TAG_WAIT_VSYNC		0x0004800EU	/* answers at the next vertical blank */
#define TAG_ANSWERED		0x80000000U	/* in a tag's size word */

/*
 * The firmware's own two pages (its virtual size and offset) are not
 * used: on the Raspberry Pi 5 it answers that it shows the second page
 * and goes on showing the first. Two pages are made through the
 * display's scaler instead (HVS_PAGES).
 */
#define TWO_PAGES		0
#if defined(RPI5) && CNF_DISP_FLIP
#define HVS_PAGES		1
#else
#define HVS_PAGES		0
#endif

#define ORDER_BGR		0		/* blue lowest */
#define ORDER_RGB		1		/* red lowest */
#define ALPHA_ENABLED		0		/* 0 is opaque */
#define ALPHA_REVERSED		1		/* 0xFF is opaque */
#define ALPHA_IGNORED		2

/* the VideoCore's bus addresses of ARM memory; the low 1GB is all it names */
#define VC_ADDR_MASK		0x3FFFFFFFU

/* when the firmware cannot say how large the display is */
#define DEFAULT_W		1280
#define DEFAULT_H		720

LOCAL UW	mb[64] __attribute__((aligned(64)));

/* ---------------------------------------------------------------- the message */

LOCAL INT	mb_at;

LOCAL void mb_begin( void )
{
	knl_memset(mb, 0, sizeof(mb));
	mb[1] = 0;			/* a request */
	mb_at = 2;
}

/* A tag with room for 'nval' words; answers where its values start */
LOCAL INT mb_tag( UW tag, INT nval, UW v0, UW v1 )
{
	INT	at;

	mb[mb_at++] = tag;
	mb[mb_at++] = (UW)nval * 4;	/* room for the answer */
	mb[mb_at++] = (UW)nval * 4;	/* what is sent */
	at = mb_at;
	mb[mb_at++] = v0;
	if ( nval > 1 ) {
		mb[mb_at++] = v1;
	}
	return at;
}

LOCAL ER mb_call( void )
{
	mb[mb_at++] = 0;		/* the end tag */
	mb[0] = (UW)mb_at * 4;
	return knl_mbox_property(mb);
}

LOCAL BOOL mb_answered( INT at )
{
	return (BOOL)( ( mb[at - 1] & TAG_ANSWERED ) != 0 );
}

/* The main screen and the displays besides it (the end of this file) */
LOCAL BOOL	fw_multi = FALSE;	/* the firmware answered SET_DISPLAY_NUM: display 0 is chosen before the main screen's tags */
LOCAL UD	main_pa = 0;		/* the main screen's buffer, which a further one must not be */
LOCAL UINT	main_fmt = DISP_FMT_XRGB8888, main_alpha = DISP_ALPHA_ANY;
LOCAL ER	fw_display( UW k );

/* ---------------------------------------------------------------- common */

/* Whether any page of [pa, pa + size) is memory this kernel hands out */
LOCAL BOOL in_use( UD pa, UD size )
{
	UD	a;

	for ( a = pa & PAGE_MASK; a < pa + size; a += PAGE_SIZE ) {
		PFRAME	*pf = knl_pa_to_pf(a);

		if ( pf != NULL && ( pf->flags & PF_RESERVED ) == 0 ) {
			return TRUE;
		}
	}
	return FALSE;
}

/* Map the pixels, every page of them, so that writes may merge on their way out */
LOCAL INT map_fb( T_DISPHW *hw )
{
	UD	size = (UD)hw->pitch * hw->height * ( ( hw->pages > 1 ) ? hw->pages : 1 );
	UD	base = hw->fb_pa & PAGE_MASK;
	UD	npages = ( hw->fb_pa + size - base + PAGE_SIZE - 1 ) / PAGE_SIZE;
	UBINT	va;

	if ( in_use(hw->fb_pa, size) ) {
		DLOG(DISP, (UB *)"disp: the framebuffer at %lx lies in memory in use; not taken\n",
			  hw->fb_pa);
		return 0;
	}
	va = (UBINT)knl_vmap_pa(base, npages, VMAP_NOCACHE);
	if ( va == 0 ) {
		return E_NOMEM;
	}
	hw->fb_va = va + (UBINT)( hw->fb_pa - base );

	return 1;
}

/* The pixel order read the other way when the board was built to say so */
LOCAL UINT order_fmt( BOOL red_lowest )
{
	if ( CNF_DISP_SWAP_RB ) {
		red_lowest = (BOOL)!red_lowest;
	}
	return red_lowest ? DISP_FMT_XBGR8888 : DISP_FMT_XRGB8888;
}

/* ---------------------------------------------------------------- the device tree */

LOCAL BOOL same( CONST UB *a, CONST char *b )
{
	while ( *a != '\0' && *a == (UB)*b ) {
		a++;
		b++;
	}
	return (BOOL)( *a == (UB)*b );
}

/*
 * A node the firmware left, as a screen. Answers 1 and fills 'hw'
 * without mapping it, or 0 when it is none this driver can send to.
 * from_dtb: the first node, the main screen's.
 */
LOCAL INT fb_of_node( CONST T_DTBFB *f, T_DISPHW *hw )
{
	hw->width  = f->width;
	hw->height = f->height;
	hw->pitch  = f->stride;
	hw->fb_pa  = f->pa;
	hw->via    = "dtb";
	/*
	 * The names give the bytes from the highest down, of a pixel read
	 * as one little endian word: a8r8g8b8 has blue in the lowest byte.
	 * An 'a' says the top byte is opacity, 0xFF opaque.
	 */
	if ( same(f->format, "a8r8g8b8") || same(f->format, "x8r8g8b8") ) {
		hw->bpp = 32;
		hw->format = order_fmt(FALSE);
	} else if ( same(f->format, "a8b8g8r8") || same(f->format, "x8b8g8r8") ) {
		hw->bpp = 32;
		hw->format = order_fmt(TRUE);
	} else if ( same(f->format, "r5g6b5") ) {
		hw->bpp = 16;
		hw->format = DISP_FMT_RGB565;
	} else {
		DLOG(DISP, (UB *)"disp: format %s is not one this driver sends\n", f->format);
		return 0;
	}
	hw->alpha = ( f->format[0] == 'a' ) ? DISP_ALPHA_FF : DISP_ALPHA_ANY;
	if ( (UD)hw->pitch * hw->height > f->size
	  || hw->pitch < hw->width * ( hw->bpp / 8 ) ) {
		DLOG(DISP, (UB *)"disp: the node's size does not hold its rows\n");
		return 0;
	}

	return 1;
}

LOCAL INT from_dtb( T_DISPHW *hw )
{
	CONST T_DTBFB	*f = &knl_dtb_fb;

	if ( f->size == 0 ) {
		DLOG(DISP, (UB *)"disp: no simple-framebuffer in the device tree\n");
		return 0;
	}
	DLOG(DISP, (UB *)"disp: simple-framebuffer in the device tree: %d x %d, stride %d, %s, at %lx\n",
		  (INT)f->width, (INT)f->height, (INT)f->stride, f->format, f->pa);
	return fb_of_node(f, hw);
}

/* ---------------------------------------------------------------- the mailbox */

/*
 * How large a screen to ask for: the display's own size, halved until
 * it is within the limit (a 3840 x 2160 display is given 1920 x 1080,
 * which the firmware scales up to it).
 */
LOCAL UINT	force_w = 0, force_h = 0;	/* a size the machine's settings ask for */

LOCAL void want_size( UINT *p_w, UINT *p_h )
{
	UINT	w = 0, h = 0;
	INT	at;

	if ( force_w != 0 && force_h != 0 ) {
		*p_w = force_w & ~7U;
		*p_h = force_h;
		return;
	}

	mb_begin();
	at = mb_tag(TAG_GET_PHYSICAL_WH, 2, 0, 0);
	if ( mb_call() == E_OK && mb_answered(at) ) {
		w = mb[at];
		h = mb[at + 1];
	}
	if ( w == 0 || h == 0 ) {
		w = DEFAULT_W;
		h = DEFAULT_H;
	}
	while ( w > CNF_DISP_MAX_W || h > CNF_DISP_MAX_H ) {
		w /= 2;
		h /= 2;
	}
	*p_w = w & ~7U;			/* rows of a whole number of cache lines */
	*p_h = h;
}

/*
 * Ask the firmware for a buffer of 'pages' screens' worth of rows, the
 * screen showing the first. Answers 1 and fills 'hw' without mapping
 * it, or 0 when the firmware does not answer or gives none. A buffer
 * of fewer pages than asked for is one page.
 */
LOCAL INT from_mailbox( T_DISPHW *hw, UINT pages )
{
	UINT	w, h;
	INT	a_phys, a_virt, a_depth, a_order, a_alpha, a_alloc, a_pitch;
	ER	er;

	want_size(&w, &h);
	DLOG(DISP, (UB *)"disp: asking the firmware for a framebuffer of %d x %d, 32 bpp, %d page%s\n",
		  (INT)w, (INT)h, (INT)pages, ( pages > 1 ) ? "s" : "");

	mb_begin();
	a_phys  = mb_tag(TAG_SET_PHYSICAL_WH, 2, w, h);
	a_virt  = mb_tag(TAG_SET_VIRTUAL_WH, 2, w, h * pages);
	(void)mb_tag(TAG_SET_VIRTUAL_OFFSET, 2, 0, 0);
	a_depth = mb_tag(TAG_SET_DEPTH, 1, 32, 0);
	a_order = mb_tag(TAG_SET_PIXEL_ORDER, 1, ORDER_BGR, 0);
	a_alpha = mb_tag(TAG_SET_ALPHA_MODE, 1, ALPHA_IGNORED, 0);
	a_alloc = mb_tag(TAG_ALLOCATE_BUFFER, 2, PAGE_SIZE, 0);
	a_pitch = mb_tag(TAG_GET_PITCH, 1, 0, 0);
	er = mb_call();
	if ( er < E_OK ) {
		DLOG(DISP, (UB *)"disp: the firmware did not answer (%d)\n", (INT)er);
		return 0;
	}
	if ( !mb_answered(a_alloc) || ( mb[a_alloc] & VC_ADDR_MASK ) == 0
	  || !mb_answered(a_phys) || !mb_answered(a_depth) || !mb_answered(a_pitch) ) {
		DLOG(DISP, (UB *)"disp: the firmware gave no framebuffer "
			  "(allocate %x %x, size %x, depth %x, pitch %x)\n",
			  mb[a_alloc - 1], mb[a_alloc], mb[a_phys - 1],
			  mb[a_depth - 1], mb[a_pitch - 1]);
		return 0;
	}

	hw->width  = mb[a_phys];
	hw->height = mb[a_phys + 1];
	hw->bpp    = mb[a_depth];
	hw->pitch  = mb[a_pitch];
	hw->fb_pa  = (UD)( mb[a_alloc] & VC_ADDR_MASK );
	hw->via    = "mailbox";
	if ( hw->bpp == 16 ) {
		hw->format = DISP_FMT_RGB565;
	} else {
		/* an order the firmware did not answer is the one asked for */
		hw->format = order_fmt(mb_answered(a_order) && mb[a_order] == ORDER_RGB);
	}
	if ( !mb_answered(a_alpha) ) {
		hw->alpha = DISP_ALPHA_ZERO;	/* opacity, 0 opaque, is the firmware's default */
	} else if ( mb[a_alpha] == ALPHA_IGNORED ) {
		hw->alpha = DISP_ALPHA_ANY;
	} else {
		hw->alpha = ( mb[a_alpha] == ALPHA_REVERSED ) ? DISP_ALPHA_FF : DISP_ALPHA_ZERO;
	}
	if ( (UD)hw->pitch * hw->height > (UD)mb[a_alloc + 1] && mb[a_alloc + 1] != 0 ) {
		DLOG(DISP, (UB *)"disp: the buffer (%d bytes) does not hold %d rows of %d\n",
			  (INT)mb[a_alloc + 1], (INT)hw->height, (INT)hw->pitch);
		return 0;
	}
	hw->pages = 1;
	if ( pages > 1 ) {
		if ( mb_answered(a_virt) && mb[a_virt + 1] >= hw->height * pages ) {
			/*
			 * The virtual size is what the firmware shows from; the size
			 * it answers for the buffer is one page's on some firmware
			 * when it holds more. The whole of it is still kept out of
			 * memory in use (map_fb), and the flip is read back.
			 */
			if ( mb[a_alloc + 1] != 0 && (UD)hw->pitch * hw->height * pages > (UD)mb[a_alloc + 1] ) {
				DLOG(DISP, (UB *)"disp: the firmware holds %d rows but says the buffer is %d bytes; "
					  "taking its %d pages\n", (INT)mb[a_virt + 1], (INT)mb[a_alloc + 1],
					  (INT)pages);
			}
			hw->pages = pages;
		} else {
			DLOG(DISP, (UB *)"disp: the firmware gave one page (virtual size %x: %d x %d, "
				  "buffer %d bytes)\n", mb[a_virt - 1], (INT)mb[a_virt],
				  (INT)mb[a_virt + 1], (INT)mb[a_alloc + 1]);
		}
	}

	return 1;
}

/* ---------------------------------------------------------------- two pages */

#if TWO_PAGES

#define FL_SPIN_US		500		/* most answers come within this */
#define FL_TMO_MS		100		/* no answer: past several refreshes */
#define FL_REFRESH_US		16667		/* a refresh at 60 Hz, when the firmware cannot say */
#define FL_SELF_US		4000		/* a flip answered this late waited for the blank itself */
#define VS_CALLS		6		/* waits for the blank timed, after one to start from */

LOCAL UW	fl_mb[16] __attribute__((aligned(64)));	/* the message of a flip or a wait */
LOCAL UINT	fl_height;			/* rows of one page */

/*
 * One tag, 'nval' words of room for its answer and 'nask' of them sent,
 * answered within FL_TMO_MS with the task asleep while it is not.
 * E_NOSPT when the firmware did not answer the tag.
 */
LOCAL ER fl_call( UW tag, INT nval, INT nask, UW v0, UW v1, UW *a0, UW *a1 )
{
	ER	er;

	knl_memset(fl_mb, 0, sizeof(fl_mb));
	fl_mb[0] = (UW)( 6 + nval ) * 4;
	fl_mb[1] = 0;			/* a request */
	fl_mb[2] = tag;
	fl_mb[3] = (UW)nval * 4;
	fl_mb[4] = (UW)nask * 4;
	fl_mb[5] = v0;
	if ( nval > 1 ) {
		fl_mb[6] = v1;
	}
	fl_mb[5 + nval] = 0;		/* the end tag */
	er = knl_mbox_property_wait(fl_mb, FL_SPIN_US, FL_TMO_MS);
	if ( er < E_OK ) {
		return er;
	}
	if ( ( fl_mb[4] & TAG_ANSWERED ) == 0 ) {
		return E_NOSPT;
	}
	if ( a0 != NULL ) {
		*a0 = fl_mb[5];
	}
	if ( a1 != NULL && nval > 1 ) {
		*a1 = fl_mb[6];
	}
	return E_OK;
}

/* The screen to show page 0 or 1; E_IO when the firmware answers another place */
LOCAL ER rpi_flip( UINT page )
{
	UW	x = ~0U, y = ~0U;
	ER	er;

	er = fl_call(TAG_SET_VIRTUAL_OFFSET, 2, 2, 0, page * fl_height, &x, &y);
	if ( er < E_OK ) {
		return er;
	}
	return ( x == 0 && y == page * fl_height ) ? E_OK : E_IO;
}

/* Until the next vertical blank */
LOCAL ER rpi_vsync( void )
{
	return fl_call(TAG_WAIT_VSYNC, 1, 1, 0, 0, NULL, NULL);
}

/* Which row the firmware says it shows from */
LOCAL ER rpi_shown( UW *p_y )
{
	return fl_call(TAG_GET_VIRTUAL_OFFSET, 2, 0, 0, 0, NULL, p_y);
}

/* So many microseconds since t0 */
LOCAL UD us_since( UD t0 )
{
	UD	now;

	(void)ts_get_mono(&now);
	return ( now - t0 ) / 1000;
}

/*
 * A buffer of two pages tried: the second page shown and the first
 * again, each read back from the firmware, and its wait for the blank
 * timed. Fills in how the screen flips, or leaves 'hw' a page.
 */
LOCAL void flip_try( T_DISPHW *hw )
{
	UD	t0, set1, set0, d[VS_CALLS], t[VS_CALLS + 1], med;
	UW	y1 = ~0U, y0 = ~0U;
	ER	er;
	INT	i, j, n;
	BOOL	even;

	fl_height = hw->height;

	(void)ts_get_mono(&t0);
	er = rpi_flip(1);
	set1 = us_since(t0);
	if ( er >= E_OK ) {
		er = rpi_shown(&y1);
	}
	if ( er >= E_OK && y1 != fl_height ) {
		er = E_IO;
	}
	(void)ts_get_mono(&t0);
	if ( er >= E_OK ) {
		er = rpi_flip(0);
	}
	set0 = us_since(t0);
	if ( er >= E_OK ) {
		er = rpi_shown(&y0);
	}
	if ( er >= E_OK && y0 != 0 ) {
		er = E_IO;
	}
	if ( er < E_OK ) {
		(void)rpi_flip(0);
		DLOG(DISP, (UB *)"disp: flip: the firmware does not show the second page "
			  "(%d; read back from row %d, then %d); one page\n",
			  (INT)er, (INT)y1, (INT)y0);
		hw->pages = 1;
		return;
	}
	DLOG(DISP, (UB *)"disp: flip: two pages of %d x %d at %lx; the firmware showed the second "
		  "from row %d in %ld us and the first again in %ld us\n",
		  (INT)hw->width, (INT)hw->height, hw->fb_pa, (INT)y1, (D)set1, (D)set0);

	hw->flip = rpi_flip;
	hw->vsync = NULL;
	hw->flip_start = TRUE;
	if ( set1 >= FL_SELF_US && set0 >= FL_SELF_US ) {
		hw->latch_us = 0;
		DLOG(DISP, (UB *)"disp: vsync: the firmware's flip answers only at the blank; "
			  "a flip is taken once it is answered\n");
		return;
	}
	hw->latch_us = FL_REFRESH_US + 1000;

	/* the wait for the blank: a refresh apart, every time, or not used */
	for ( n = 0; n <= VS_CALLS; n++ ) {
		er = rpi_vsync();
		if ( er < E_OK ) {
			break;
		}
		(void)ts_get_mono(&t[n]);
	}
	if ( n <= VS_CALLS ) {
		DLOG(DISP, (UB *)"disp: vsync: no wait for the vertical blank (%s, %d); a flip is taken "
			  "to be taken %d us after it is made\n",
			  ( er == E_NOSPT ) ? "tag 0004800e not answered"
			  : ( er == E_TMOUT ) ? "no answer" : "error", (INT)er, (INT)hw->latch_us);
		return;
	}
	for ( i = 0; i < VS_CALLS; i++ ) {
		UD	v = ( t[i + 1] - t[i] ) / 1000;

		for ( j = i; j > 0 && d[j - 1] > v; j-- ) {
			d[j] = d[j - 1];
		}
		d[j] = v;
	}
	med = ( d[VS_CALLS / 2 - 1] + d[VS_CALLS / 2] ) / 2;
	even = (BOOL)( med >= 5000 && med <= 50000
		       && d[0] >= med - med / 4 && d[VS_CALLS - 1] <= med + med / 4 );
	if ( !even ) {
		DLOG(DISP, (UB *)"disp: vsync: the waits for the blank came %ld to %ld us apart, "
			  "not a refresh apart; not used, a flip is taken to be taken %d us after it is made\n",
			  (D)d[0], (D)d[VS_CALLS - 1], (INT)hw->latch_us);
		return;
	}
	hw->vsync = rpi_vsync;
	hw->latch_us = (UINT)( med + med / 8 );
	DLOG(DISP, (UB *)"disp: vsync: the waits for the blank came every %ld us (%ld to %ld, %d Hz); "
		  "a send within %d us of a flip waits for the next blank\n",
		  (D)med, (D)d[0], (D)d[VS_CALLS - 1], (INT)( ( 1000000 + med / 2 ) / med ),
		  (INT)hw->latch_us);
}

/*
 * A buffer of two pages in place of the node's one, at the node's size.
 * Answers 1 with 'hw' mapped (of two pages or, when the firmware gave
 * one, of one), or 0 to take the node.
 */
LOCAL INT two_pages( CONST T_DISPHW *node, T_DISPHW *hw )
{
	UW	tw = 0, th = 0;
	INT	at, r;

	mb_begin();
	at = mb_tag(TAG_TEST_VIRTUAL_WH, 2, node->width, node->height * 2);
	if ( mb_call() == E_OK && mb_answered(at) ) {
		tw = mb[at];
		th = mb[at + 1];
		if ( th < node->height * 2 ) {
			/*
			 * The test answers the size the firmware holds now on some
			 * firmware, whatever was asked: only a buffer actually asked
			 * for says how many pages there can be.
			 */
			DLOG(DISP, (UB *)"disp: flip: asked without a buffer, the firmware answers %d x %d "
				  "for two pages of %d x %d; asking for the buffer all the same\n",
				  (INT)tw, (INT)th, (INT)node->width, (INT)node->height);
		}
	}

	knl_memset(hw, 0, sizeof(*hw));
	force_w = node->width;
	force_h = node->height;
	r = from_mailbox(hw, 2);
	force_w = force_h = 0;
	if ( r <= 0 ) {
		DLOG(DISP, (UB *)"disp: flip: no buffer of two pages; the node's one page\n");
		return 0;
	}
	if ( hw->fb_pa == node->fb_pa ) {
		/*
		 * The firmware kept the buffer it had: the screen still reads it
		 * the way the node says, whatever order and alpha it answered
		 */
		hw->format = node->format;
		hw->alpha = node->alpha;
		hw->pitch = node->pitch;
		DLOG(DISP, (UB *)"disp: flip: the firmware kept its buffer; its pixels as the node says\n");
	}
	r = map_fb(hw);
	if ( r <= 0 ) {
		DLOG(DISP, (UB *)"disp: flip: the firmware's new buffer at %lx cannot be used; back to "
			  "the node's, which the firmware may no longer show (make DISP_FLIP=0)\n",
			  hw->fb_pa);
		return 0;
	}
	if ( hw->pages > 1 ) {
		flip_try(hw);
	}
	return 1;
}

#endif /* TWO_PAGES */

/* ---------------------------------------------------------------- the scaler */

#ifdef RPI5
/*
 * The display's scaler (HVS) reads, each frame, a list of the planes it
 * shows, each with the address of its pixels. The firmware made that
 * list for its framebuffer; showing another page is writing another
 * address there. Before anything is written, how the list holds the
 * framebuffer's address is looked for and written out: every word of
 * the lists' memory that holds it in one of the forms an address may
 * take, with the words round it. Only read.
 *
 * Only words the scaler has are read. Its registers come first, then
 * the lists' memory at HVS_DL_START, as many words as the register at
 * 4 says; the rest of the range the device tree gives has holes that
 * answer a read with an SError. Which registers there are depends on
 * the chip's stepping, told by the low byte of the first: 0x53 for C0
 * (the Raspberry Pi 5 of 4 and 8 GB), 0x54 for D0 (the 2 GB one, the
 * Raspberry Pi 500), whose registers lie elsewhere with gaps between.
 */
#define HVS_PATH	"/hvs@107c580000"
#define HVS_FORMS	6
#define HVS_PTRS	4		/* the lists' words found holding the address */
#define HVS_DL_START	0x4000		/* the lists' memory, from the registers' start */
#define HVS_DL_SIZE	1		/* the register that holds its size in words */
#define HVS_VER_C0	0x53
#define HVS_VER_D0	0x54

IMPORT UD	knl_fb_page2;		/* pfalloc.c */

LOCAL volatile UW	*hvs_ptr[HVS_PTRS];	/* the words of the lists that hold the address */
LOCAL INT		hvs_nptr = 0;
LOCAL UBINT		hvs_regs = 0;		/* the scaler's registers, virtually */
LOCAL UD		hvs_size = 0;		/* bytes of them that may be looked at */
LOCAL UW		hvs_ver = 0;		/* the stepping, the first register's low byte */

/*
 * The registers of a D0 scaler (and of one not known), as byte ranges
 * [from, to): the only ones read at that stepping when the word that
 * changes each frame is looked for
 */
LOCAL CONST UH hvs_d0_regs[][2] = {
	{ 0x000, 0x018 }, { 0x020, 0x040 }, { 0x0d0, 0x0f4 }, { 0x0fc, 0x12c },
	{ 0x140, 0x16c }, { 0x180, 0x1ac }
};

/* Whether the register at a byte offset may be read */
LOCAL BOOL hvs_reg_ok( UW off )
{
	INT	i;

	if ( hvs_ver == HVS_VER_C0 ) {
		return (BOOL)( off < 0x200 );
	}
	for ( i = 0; i < (INT)( sizeof(hvs_d0_regs) / sizeof(hvs_d0_regs[0]) ); i++ ) {
		if ( off >= hvs_d0_regs[i][0] && off < hvs_d0_regs[i][1] ) return TRUE;
	}
	return FALSE;
}

/*
 * The scaler's three channels: 0 feeds the PixelValve of HDMI0, 1 that
 * of HDMI1, 2 the writeback and the DSI and DPI blocks. Each channel's
 * registers lie together, where the stepping puts them. Its status says
 * whether it runs (bits 14-13: 0 off, 1 starting, 2 running, 3 at the end
 * of a frame); its DL register holds where in the lists' memory the list
 * it now reads starts (bits 11-0, in words). A list is a row of entries,
 * the first word of each saying how many words the entry has (bits
 * 29-24); a word with bit 31 set in place of an entry ends it.
 */
#define HVS_CHANS		3
#define HVS_CONTROL		0x20
#define HC_CTRL0		0
#define HC_CTRL1		1
#define HC_BGND			2
#define HC_LPTRS		3
#define HC_COB			4
#define HC_STATUS		5
#define HC_DL			6
#define HC_N			7
#define HVS_ST_MODE(s)		( ( (s) >> 13 ) & 3U )
#define HVS_ST_RUN		2U
#define HVS_CTL0_END		0x80000000U
#define HVS_CTL0_SIZE(w)	( ( (w) >> 24 ) & 0x3FU )
#define HVS_LIST_MAX		48	/* words of a list written out at most */

LOCAL CONST UH hvs_c0_chan[HVS_CHANS] = { 0x030, 0x050, 0x070 };
LOCAL CONST UH hvs_d0_chan[HVS_CHANS] = { 0x100, 0x140, 0x180 };
LOCAL CONST UB hvs_c0_off[HC_N] = { 0x00, 0x04, 0x08, 0x0c, 0x10, 0x14, 0x18 };
LOCAL CONST UB hvs_d0_off[HC_N] = { 0x00, 0x04, 0x08, 0x10, 0x14, 0x18, 0x1c };

/* Register r of channel c; FALSE when the stepping is not one whose registers are known */
LOCAL BOOL hvs_chan( INT c, INT r, UW *p_v )
{
	UW	off;

	if ( hvs_regs == 0 || c < 0 || c >= HVS_CHANS || r < 0 || r >= HC_N ) {
		return FALSE;
	}
	if ( hvs_ver == HVS_VER_C0 ) {
		off = (UW)hvs_c0_chan[c] + hvs_c0_off[r];
	} else if ( hvs_ver == HVS_VER_D0 ) {
		off = (UW)hvs_d0_chan[c] + hvs_d0_off[r];
	} else {
		return FALSE;
	}
	if ( !hvs_reg_ok(off) ) {
		return FALSE;
	}
	*p_v = ((volatile UW *)hvs_regs)[off / 4];
	return TRUE;
}

/* The lists' memory, in words from the registers' start: [*p_from, *p_to) */
LOCAL void hvs_lists( UD *p_from, UD *p_to )
{
	volatile UW	*w = (volatile UW *)hvs_regs;

	*p_from = HVS_DL_START / 4;
	*p_to = *p_from + w[HVS_DL_SIZE];
	if ( *p_to > hvs_size / 4 ) {
		*p_to = hvs_size / 4;
	}
}

LOCAL void hvs_probe( UD fb_pa )
{
	static CONST char *CONST form[HVS_FORMS] = { "as it is", "in 16ths", "in 256ths", "in pages",
						     "with the bus's top bits", "its top word" };
	CONST UB	*reg;
	INT		len, k, found = 0;
	UD		pa, size, i, from, to;
	UW		want[HVS_FORMS];
	volatile UW	*w;

	reg = knl_dtb_prop(HVS_PATH, "reg", &len);
	if ( reg == NULL || len < 16 ) {
		DLOG(DISP, (UB *)"hvs: no node %s\n", HVS_PATH);
		return;
	}
	pa = ( (UD)reg[0] << 56 ) | ( (UD)reg[1] << 48 ) | ( (UD)reg[2] << 40 ) | ( (UD)reg[3] << 32 )
	   | ( (UD)reg[4] << 24 ) | ( (UD)reg[5] << 16 ) | ( (UD)reg[6] << 8 ) | (UD)reg[7];
	size = ( (UD)reg[8] << 56 ) | ( (UD)reg[9] << 48 ) | ( (UD)reg[10] << 40 ) | ( (UD)reg[11] << 32 )
	     | ( (UD)reg[12] << 24 ) | ( (UD)reg[13] << 16 ) | ( (UD)reg[14] << 8 ) | (UD)reg[15];
	if ( size > 0x40000 ) size = 0x40000;
	want[0] = (UW)fb_pa;
	want[1] = (UW)( fb_pa >> 4 );
	want[2] = (UW)( fb_pa >> 8 );
	want[3] = (UW)( fb_pa >> 12 );
	want[4] = (UW)fb_pa | 0xC0000000U;
	want[5] = (UW)( fb_pa >> 32 );
	w = (volatile UW *)DEV_BASE(pa);
	hvs_regs = (UBINT)w;
	hvs_size = size;
	DLOG(DISP, (UB *)"hvs: at %lx, %lx bytes; looking for the framebuffer %lx\n", pa, size, fb_pa);
	hvs_ver = w[0] & 0xFF;
	DLOG(DISP, (UB *)"hvs: first words");
	for ( i = 0; i < 6; i++ ) DLOG(DISP, (UB *)" %08x", w[i]);
	DLOG(DISP, (UB *)"\n");
	from = HVS_DL_START / 4;
	to = from + w[HVS_DL_SIZE];
	if ( to > size / 4 ) to = size / 4;
	DLOG(DISP, (UB *)"hvs: stepping %s (%02x), lists at %lx..%lx\n",
		  ( hvs_ver == HVS_VER_C0 ) ? "C0" : ( hvs_ver == 0x54 ) ? "D0" : "not known",
		  hvs_ver, from * 4, to * 4);
	for ( i = from; i < to && found < 12; i++ ) {
		UW	v = w[i];

		for ( k = 0; k < HVS_FORMS - 1; k++ ) {
			if ( v == want[k] && v != 0 ) {
				UD	j;

				found++;
				if ( k == 0 && hvs_nptr < HVS_PTRS ) hvs_ptr[hvs_nptr++] = &w[i];
				DLOG(DISP, (UB *)"hvs: word %lx holds it %s:", i * 4, form[k]);
				for ( j = ( i >= from + 8 ) ? i - 8 : from; j < i + 8 && j < to; j++ ) {
					DLOG(DISP, (UB *)"%s%08x", ( j == i ) ? " [" : " ", w[j]);
					if ( j == i ) DLOG(DISP, (UB *)"]");
				}
				DLOG(DISP, (UB *)"\n");
			}
		}
	}
	if ( found == 0 ) DLOG(DISP, (UB *)"hvs: no word holds the framebuffer's address in any form looked for\n");
}

/*
 * Two pages through the scaler: the first is the firmware's buffer, the
 * second the one kept for it from the start (pfalloc.c), and a flip
 * writes the address of the one to show into each list's word that held
 * the first's. The scaler reads its list at the start of a frame, so a
 * flip is taken whole at the next one; there is no wait here for it.
 */
LOCAL UW	hvs_addr[2];
LOCAL UINT	hvs_shown = 0;		/* the page the last flip showed */

/*
 * When a flip has been taken. The scaler's registers hold a word that
 * changes once each frame, or twice (going into the vertical blank and
 * out of it); it is found at start-up by reading the first of them over
 * several frames and taking one that changed so often, no more and no
 * less. A flip is taken once a blank that began after it has ended: in
 * the blank the scaler reads its lists anew.
 *
 * The word is then watched over several frames more, each change timed,
 * for the refresh as a clock (disp.c): with two changes a frame, the
 * value it holds the longer is the one outside the blank, a change to it
 * is the end of a blank, and the time the other value lasts is the
 * blank's; with one, each change is taken for the end of a blank. The
 * period is the time from the first end seen to the last over their
 * number. Each wait for the blank sets the clock again by the end it
 * saw, so it does not drift.
 */
#define HVS_FC_WORDS	128		/* the registers looked at */
#define HVS_FC_US	120000		/* for so long: seven frames at 60 Hz */
#define HVS_CL_CHANGES	32		/* changes timed for the clock */
#define HVS_CL_US	150000		/* for at most so long */

LOCAL volatile UW	*hvs_fc = NULL;	/* the word that changes each frame */
LOCAL UW		hvs_fc_flip;	/* what it held at the last flip */
LOCAL INT		hvs_fc_edges;	/* how often it changes in a frame: 1 or 2 */
LOCAL UW		hvs_fc_idle;	/* with two: what it holds outside the blank */
LOCAL UD		hvs_frame_ns = 0;	/* the refresh, 0 when it could not be timed */
LOCAL UD		hvs_blank_ns = 0;
LOCAL UD		hvs_seen = 0;	/* when the end of a blank was last seen, ns */

LOCAL UD hvs_blank_seen( void )
{
	return hvs_seen;
}

/* The changes of the word timed, and the clock worked out from them */
LOCAL void hvs_clock_find( void )
{
	UD	at[HVS_CL_CHANGES], t0, now, held[2] = { 0, 0 }, first = 0, last = 0, d, f;
	UW	val[HVS_CL_CHANGES], v, was;
	INT	n = 0, i, ends = 0, nb = 0, bad = 0;

	was = *hvs_fc;
	(void)ts_get_mono(&t0);
	now = t0;
	while ( n < HVS_CL_CHANGES && now - t0 < (UD)HVS_CL_US * 1000 ) {
		v = *hvs_fc;
		(void)ts_get_mono(&now);
		if ( v != was ) {
			at[n] = now;
			val[n] = v;
			n++;
			was = v;
		}
	}
	if ( n < 6 ) {
		DLOG(DISP, (UB *)"hvs: clock: %d changes in %d ms; no clock\n", n, HVS_CL_US / 1000);
		return;
	}
	if ( hvs_fc_edges == 2 ) {
		for ( i = 2; i < n; i++ ) {
			if ( val[i] != val[i - 2] ) {
				DLOG(DISP, (UB *)"hvs: clock: the word takes more than two values; no clock\n");
				return;
			}
		}
		/* the value held the longer, over the whole changes, is the one outside the blank */
		for ( i = 0; i + 1 < n; i++ ) {
			held[i & 1] += at[i + 1] - at[i];
		}
		hvs_fc_idle = ( held[0] >= held[1] ) ? val[0] : val[1];
	}
	for ( i = 0; i < n; i++ ) {
		if ( hvs_fc_edges == 2 && val[i] != hvs_fc_idle ) {
			if ( i + 1 < n ) {
				hvs_blank_ns += at[i + 1] - at[i];
				nb++;
			}
			continue;
		}
		if ( ends == 0 ) first = at[i];
		last = at[i];
		ends++;
	}
	if ( ends < 3 ) {
		DLOG(DISP, (UB *)"hvs: clock: %d ends of a blank seen; no clock\n", ends);
		hvs_blank_ns = 0;
		return;
	}
	f = ( last - first ) / (UD)( ends - 1 );
	hvs_blank_ns = ( nb > 0 ) ? hvs_blank_ns / (UD)nb : 0;
	/* every end seen a whole number of periods from the first, within a fiftieth of one */
	for ( i = 0; i < n; i++ ) {
		if ( hvs_fc_edges == 2 && val[i] != hvs_fc_idle ) continue;
		d = ( at[i] - first ) % f;
		if ( d > f / 50 && f - d > f / 50 ) bad++;
	}
	if ( f < 5000000 || f > 50000000 || bad > 0 ) {
		DLOG(DISP, (UB *)"hvs: clock: ends of a blank %ld us apart, %d off it; no clock\n",
			  (D)( f / 1000 ), bad);
		hvs_blank_ns = 0;
		return;
	}
	hvs_frame_ns = f;
	hvs_seen = last;
	DLOG(DISP, (UB *)"hvs: clock: a frame every %ld.%02ld us (%d ends of a blank timed), its blank %ld us\n",
		  (D)( f / 1000 ), (D)( f % 1000 / 10 ), ends, (D)( hvs_blank_ns / 1000 ));
}

LOCAL void hvs_frame_find( void )
{
	volatile UW	*w = (volatile UW *)hvs_regs;
	UW		last[HVS_FC_WORDS];
	UH		changes[HVS_FC_WORDS];
	UD		t0, now;
	INT		i, best = -1;

	if ( hvs_regs == 0 ) return;
	for ( i = 0; i < HVS_FC_WORDS; i++ ) {
		last[i] = hvs_reg_ok((UW)i * 4) ? w[i] : 0;
		changes[i] = 0;
	}
	(void)ts_get_mono(&t0);
	do {
		for ( i = 0; i < HVS_FC_WORDS; i++ ) {
			UW	v;

			if ( !hvs_reg_ok((UW)i * 4) ) continue;
			v = w[i];

			if ( v != last[i] ) {
				last[i] = v;
				if ( changes[i] < 0xFFFF ) changes[i]++;
			}
		}
		(void)ts_get_mono(&now);
	} while ( now - t0 < (UD)HVS_FC_US * 1000 );
	for ( i = 0; i < HVS_FC_WORDS; i++ ) {
		if ( changes[i] != 0 ) {
			DLOG(DISP, (UB *)"hvs: register %x changed %d times in %d ms (now %08x)\n", i * 4,
				  (INT)changes[i], HVS_FC_US / 1000, last[i]);
		}
		/* 60 Hz gives 7 in 120 ms, 50 Hz 6: a frame each; twice that, a blank each */
		if ( best < 0 && changes[i] >= 5 && changes[i] <= 9 ) {
			best = i;
			hvs_fc_edges = 1;
		} else if ( best < 0 && changes[i] >= 11 && changes[i] <= 17 ) {
			best = i;
			hvs_fc_edges = 2;
		}
	}
	if ( best >= 0 ) {
		hvs_fc = &w[best];
		DLOG(DISP, (UB *)"hvs: the frames counted at register %x, %d change%s a frame\n", best * 4,
			  hvs_fc_edges, ( hvs_fc_edges > 1 ) ? "s" : "");
		hvs_clock_find();
	} else {
		DLOG(DISP, (UB *)"hvs: no register changes once a frame; a flip is waited for a frame's time\n");
	}
}

/*
 * Until the last flip has been taken: the end of a blank that began
 * after it. Where it is not known which value is the blank's, the word
 * changing as often as it does in a frame since the flip will do.
 */
LOCAL ER hvs_vsync( void )
{
	UD	t0, now;

	if ( hvs_fc == NULL ) {
		return E_NOSPT;
	}
	UW	last = hvs_fc_flip, v;
	INT	edges = 0;
	BOOL	began = FALSE;

	/*
	 * Read without sleeping, as the frames were counted: with two changes
	 * a frame the word holds its other value only through the blank, well
	 * under a millisecond, and a sleep of a tick would step over it. It
	 * is waited for only within a frame of the flip before; disp.c sleeps
	 * until shortly before the blank where its clock says when that is.
	 */
	(void)ts_get_mono(&t0);
	for ( ;; ) {
		v = *hvs_fc;
		if ( v != last ) {
			(void)ts_get_mono(&now);
			last = v;
			if ( hvs_fc_edges == 2 && hvs_frame_ns != 0 ) {
				if ( v != hvs_fc_idle ) {
					began = TRUE;		/* a blank begun after the flip */
					continue;
				}
				hvs_seen = now;
				if ( began ) {
					return E_OK;
				}
				continue;			/* the end of the blank the flip was made in */
			}
			if ( hvs_fc_edges == 1 ) {
				hvs_seen = now;
			}
			if ( ++edges >= hvs_fc_edges ) {
				return E_OK;
			}
			continue;
		}
		(void)ts_get_mono(&now);
		if ( now - t0 > 40000000ULL ) {
			return E_TMOUT;		/* past two frames: the counting is not what it seemed */
		}
	}
}

LOCAL ER hvs_flip( UINT page )
{
	INT	k;

	if ( page > 1 || hvs_nptr == 0 ) {
		return E_PAR;
	}
	if ( hvs_fc != NULL ) {
		hvs_fc_flip = *hvs_fc;
	}
	for ( k = 0; k < hvs_nptr; k++ ) {
		*hvs_ptr[k] = hvs_addr[page];
	}
	hvs_shown = page;
	DeviceBarrier();
	return E_OK;
}

/*
 * The words a flip writes, looked for again after the firmware was
 * asked for a further display's buffer: it may then have written its
 * lists anew, elsewhere in their memory, and the words found at the start
 * may since belong to another display's list. Every word that holds
 * either page's address is taken, and the page shown now written back to
 * them, so that the screen goes on showing what disp.c last flipped to.
 * When no word holds either, the firmware no longer shows the main
 * screen from these pages; the words found before are kept, and it is
 * written out. Called with the screen driver's lock held: no flip comes
 * in between.
 */
LOCAL void hvs_refind( void )
{
	volatile UW	*w = (volatile UW *)hvs_regs;
	volatile UW	*got[HVS_PTRS];
	UD		i, from, to;
	INT		n = 0, k;

	if ( hvs_regs == 0 || hvs_nptr == 0 || hvs_addr[0] == 0 ) {
		return;				/* the screen is not flipped through the lists */
	}
	hvs_lists(&from, &to);
	for ( i = from; i < to && n < HVS_PTRS; i++ ) {
		if ( w[i] == hvs_addr[0] || w[i] == hvs_addr[1] ) {
			got[n++] = &w[i];
		}
	}
	DLOG(DISP, (UB *)"hvs: the flip's words looked for again: %d before (", hvs_nptr);
	for ( k = 0; k < hvs_nptr; k++ ) {
		DLOG(DISP, (UB *)"%s%lx", ( k > 0 ) ? " " : "", (UD)( (UBINT)hvs_ptr[k] - hvs_regs ));
	}
	DLOG(DISP, (UB *)"), %d now (", n);
	for ( k = 0; k < n; k++ ) {
		DLOG(DISP, (UB *)"%s%lx=%08x", ( k > 0 ) ? " " : "", (UD)( (UBINT)got[k] - hvs_regs ), *got[k]);
	}
	DLOG(DISP, (UB *)"), page %d shown\n", (INT)hvs_shown);
	if ( n == 0 ) {
		DLOG(DISP, (UB *)"hvs: no list holds either page now; the words found before are kept\n");
		return;
	}
	for ( k = 0; k < n; k++ ) {
		hvs_ptr[k] = got[k];
		*got[k] = hvs_addr[hvs_shown];
	}
	hvs_nptr = n;
	DeviceBarrier();
}

LOCAL INT hvs_pages( CONST T_DISPHW *node, T_DISPHW *hw )
{
	UD	size = (UD)node->pitch * node->height;
	UD	npages = ( size + PAGE_SIZE - 1 ) / PAGE_SIZE;
	UBINT	va2;

	if ( hvs_nptr == 0 || knl_fb_page2 == 0 || knl_fb_page2 + size > 0x100000000ULL ) {
		DLOG(DISP, (UB *)"hvs: no two pages (%d words, second page at %lx); one page\n", hvs_nptr,
			  knl_fb_page2);
		return 0;
	}
	*hw = *node;
	hw->pages = 1;
	if ( map_fb(hw) <= 0 ) {
		return 0;
	}
	va2 = (UBINT)knl_vmap_pa(knl_fb_page2, npages, VMAP_NOCACHE);
	if ( va2 == 0 ) {
		DLOG(DISP, (UB *)"hvs: the second page at %lx cannot be mapped; one page\n", knl_fb_page2);
		return 1;
	}
	hvs_addr[0] = (UW)node->fb_pa;
	hvs_addr[1] = (UW)knl_fb_page2;
	hw->page2_va = va2;
	hw->pages = 2;
	hw->flip = hvs_flip;
	hvs_frame_find();
	hw->vsync = ( hvs_fc != NULL ) ? hvs_vsync : NULL;
	hw->latch_us = 17667;		/* a frame at 60 Hz, the most a flip takes */
	if ( hvs_frame_ns != 0 ) {
		hw->frame_ns = hvs_frame_ns;
		hw->blank_ns = hvs_blank_ns;
		hw->blank_seen = hvs_blank_seen;
		hw->latch_us = (UINT)( hvs_frame_ns / 1000 + 1000 );
	}
	hw->flip_start = TRUE;
	DLOG(DISP, (UB *)"hvs: two pages, %lx and %lx, shown in turn through %d words of the scaler's lists\n",
		  node->fb_pa, knl_fb_page2, hvs_nptr);
	return 1;
}
#endif

/* ---------------------------------------------------------------- start-up */

LOCAL INT hw_init( T_DISPHW *hw );

/* The main screen found, and what a further display's buffer is told from and made like kept */
EXPORT INT knl_disp_hw_init( T_DISPHW *hw )
{
	INT	r = hw_init(hw);

	if ( r > 0 ) {
		main_pa = hw->fb_pa;
		main_fmt = hw->format;
		main_alpha = hw->alpha;
	}
	return r;
}

LOCAL INT hw_init( T_DISPHW *hw )
{
	T_DISPHW	node;
	INT		r;
	BOOL		have_node, node_first;

	if ( hw == NULL ) {
		return E_PAR;
	}
	knl_memset(&node, 0, sizeof(node));
	have_node = (BOOL)( from_dtb(&node) > 0 );
#ifdef RPI5
	if ( have_node ) {
		hvs_probe(node.fb_pa);
	}
#endif
	node_first = (BOOL)( have_node && node.bpp == 32
			     && node.width <= CNF_DISP_MAX_W && node.height <= CNF_DISP_MAX_H );

	if ( node_first ) {
#if TWO_PAGES
		if ( two_pages(&node, hw) > 0 ) {
			return 1;
		}
#endif
#if HVS_PAGES
		if ( hvs_pages(&node, hw) > 0 ) {
			return 1;
		}
#endif
		*hw = node;
		hw->pages = 1;
		r = map_fb(hw);
		if ( r != 0 ) {
			return r;
		}
	}
	knl_memset(hw, 0, sizeof(*hw));
	if ( from_mailbox(hw, TWO_PAGES ? 2 : 1) > 0 ) {
		r = map_fb(hw);
#if TWO_PAGES
		if ( r > 0 && hw->pages > 1 ) {
			flip_try(hw);
		}
#endif
		if ( r != 0 ) {
			return r;
		}
	}
	if ( have_node && !node_first ) {
		*hw = node;
		hw->pages = 1;
		return map_fb(hw);
	}

	return 0;				/* no screen: serial only */
}

/*
 * Another size: a new buffer asked of the firmware at that size and
 * mapped, of two pages when the screen flips. A screen the firmware will
 * not give a buffer for keeps the one it has.
 */
EXPORT INT knl_disp_hw_setmode( T_DISPHW *hw, UINT w, UINT h )
{
	T_DISPHW	n;
	INT		r;
	BOOL		flips;

	if ( hw == NULL || w < 320 || h < 200 || w > CNF_DISP_MAX_W || h > CNF_DISP_MAX_H ) {
		return 0;
	}
	flips = (BOOL)( hw->flip != NULL && hw->pages > 1 );
	if ( fw_multi && fw_display(0) < E_OK ) {
		return 0;			/* the tags would act on another display */
	}
	knl_memset(&n, 0, sizeof(n));
	force_w = w;
	force_h = h;
	r = from_mailbox(&n, flips ? 2 : 1);
	force_w = force_h = 0;
	if ( r <= 0 || n.width != ( w & ~7U ) || n.height != h ) {
		return 0;
	}
	r = map_fb(&n);
	if ( r <= 0 ) {
		return 0;
	}
	main_pa = n.fb_pa;
#if TWO_PAGES
	if ( flips && n.pages > 1 ) {
		n.flip = hw->flip;
		n.vsync = hw->vsync;
		n.latch_us = hw->latch_us;
		n.flip_start = hw->flip_start;
		fl_height = n.height;
	} else {
		n.pages = 1;
	}
#else
	n.pages = 1;
#endif
	*hw = n;
	return 1;
}

/* ---------------------------------------------------------------- the displays besides the main one */

/*
 * The firmware drives each display of its own, and keeps a framebuffer
 * for as many of them as config.txt's max_framebuffers says (0 to 2; 1
 * by default before the Raspberry Pi 4, 2 on it). Its property
 * interface numbers them from 0, the main screen's being 0:
 *
 *   GET_NUM_DISPLAYS	how many it drives (those with something plugged in)
 *   GET_DISPLAY_ID	what display number k is: 2 HDMI0, 7 HDMI1, ...
 *   GET_DISPLAY_SETTINGS	how display k is set: its size, depth, row
 *			stride, virtual size and offset, and its buffer's bus
 *			address, 0 when it has none
 *   SET_DISPLAY_NUM	the display the framebuffer tags that follow act
 *			on, until another is set; a call of its own, since a
 *			firmware that does not know it would refuse a list
 *			holding it
 *
 * A further display's buffer is found, in this order, with nothing
 * changed on the screens until the last:
 *
 *   1 a simple-framebuffer node of the device tree after the main one's
 *     (the firmware's buffer for it, kept from the page allocator from
 *     the start, dtb.c and pfalloc.c)
 *   2 the buffer GET_DISPLAY_SETTINGS names, with its size, depth and
 *     stride
 *   3 one asked for: the display chosen with SET_DISPLAY_NUM, the same
 *     tags as the main screen's (from_mailbox) at the size the firmware
 *     answers for it, and display 0 chosen again. Refused when the
 *     firmware does not answer SET_DISPLAY_NUM with the number, or gives
 *     the main screen's buffer.
 *
 * Each is an output (dispout.c) put right of the main screen, of the
 * size the firmware set it to: its mode is not changed here (the output
 * has no commit), and the firmware scales it to the display. Its EDID
 * is read through the firmware (GET_EDID_BLOCK_DISPLAY, the display's
 * id given). One page, sent to without flipping.
 *
 * tessronos.disp2= on the command line: off (no further display),
 * passive (1 and 2 only), fake (a second display made up, its buffer in
 * memory, for trying the path where the firmware has one display);
 * otherwise all three. Every answer of the firmware is written on the
 * console; a display that cannot be used is left out, and the main
 * screen goes on as it is.
 */
#define TAG_GET_EDID_DISPLAY	0x00030023U
#define TAG_GET_NUM_DISPLAYS	0x00040013U
#define TAG_GET_DISPLAY_SETTINGS 0x00040014U
#define TAG_GET_DISPLAY_ID	0x00040016U
#define TAG_SET_DISPLAY_NUM	0x00048013U

#define DSET_WORDS		11		/* display_num, width ... virtual offsets: 9 words, the bus address: 2 */
#define DISP_ID_HDMI0		2
#define DISP_ID_HDMI1		7
#define FAKE_W			1024		/* the made-up display's */
#define FAKE_H			768

#define D2_ALL			0
#define D2_OFF			1
#define D2_PASSIVE		2
#define D2_FAKE			3

typedef struct {
	UW		num;		/* the firmware's number for it */
	UW		id;		/* GET_DISPLAY_ID's answer, ~0 when not answered */
	BOOL		ok;		/* hw holds its buffer, mapped */
	char		name[16];
	T_DISPOUTHW	ops;
	T_DISPHW	hw;
} FWDISP;

LOCAL FWDISP	*fwd = NULL;		/* one for each display besides the main one */
LOCAL INT	fwd_n = 0;
LOCAL BOOL	fwd_scanned = FALSE;
LOCAL UW	ed_mb[48] __attribute__((aligned(64)));	/* the EDID's message, apart from mb: read while the main screen is set */

/* The framebuffer tags to act on display k from now: E_OK when the firmware answered with it */
LOCAL ER fw_display( UW k )
{
	INT	at;
	ER	er;

	mb_begin();
	at = mb_tag(TAG_SET_DISPLAY_NUM, 1, k, 0);
	er = mb_call();
	if ( er < E_OK ) {
		return er;
	}
	if ( !mb_answered(at) ) {
		return E_NOSPT;
	}
	return ( mb[at] == k ) ? E_OK : E_IO;
}

/* One tag of a word asked with v and a word answered; E_NOSPT when it was not answered */
LOCAL ER fw_word( UW tag, UW v, UW *p_ans )
{
	INT	at;
	ER	er;

	mb_begin();
	at = mb_tag(tag, 1, v, 0);
	er = mb_call();
	if ( er < E_OK ) {
		return er;
	}
	if ( !mb_answered(at) ) {
		return E_NOSPT;
	}
	*p_ans = mb[at];
	return E_OK;
}

/*
 * The EDID of the display the output is, through the firmware: block 0
 * and as many extensions as it says, up to max bytes. A block whose
 * bytes do not add up to 0 ends it. How many bytes, 0 when none.
 */
LOCAL INT fw_edid( void *ctx, UB *buf, INT max )
{
	CONST FWDISP	*d = (CONST FWDISP *)ctx;
	INT		blk, nblk = 1, n = 0, i, sum;

	if ( d->id == ~0U ) {
		return 0;
	}
	for ( blk = 0; blk < nblk && n + DISP_EDID_BLOCK <= max; blk++ ) {
		knl_memset(ed_mb, 0, sizeof(ed_mb));
		ed_mb[0] = (UW)( 6 + 34 ) * 4;
		ed_mb[2] = TAG_GET_EDID_DISPLAY;
		ed_mb[3] = 34 * 4;		/* the block, a status word and 128 bytes */
		ed_mb[4] = 2 * 4;
		ed_mb[5] = (UW)blk;
		ed_mb[6] = d->id;
		ed_mb[5 + 34] = 0;		/* the end tag */
		if ( knl_mbox_property(ed_mb) < E_OK || ( ed_mb[4] & TAG_ANSWERED ) == 0 || ed_mb[6] != 0 ) {
			break;
		}
		knl_memcpy(buf + n, &ed_mb[7], DISP_EDID_BLOCK);
		for ( i = 0, sum = 0; i < DISP_EDID_BLOCK; i++ ) {
			sum += buf[n + i];
		}
		if ( ( sum & 0xFF ) != 0 ) {
			break;
		}
		if ( blk == 0 ) {
			nblk = 1 + buf[126];
		}
		n += DISP_EDID_BLOCK;
	}
	return n;
}

LOCAL INT fw_detect( void *ctx )
{
	(void)ctx;
	return DISP_ST_ON;		/* the firmware counts only the displays plugged in */
}

/* A buffer at [pa, pa + size) clear of the main screen's two pages */
LOCAL BOOL clear_of_main( UD pa, UD size )
{
	if ( pa == main_pa ) {
		return FALSE;
	}
#if HVS_PAGES
	if ( knl_fb_page2 != 0 && pa < knl_fb_page2 + size && knl_fb_page2 < pa + size ) {
		return FALSE;
	}
#endif
	return TRUE;
}

/* 1: a further simple-framebuffer node of the device tree as display d's buffer */
LOCAL BOOL buf_node( FWDISP *d, INT k )
{
	CONST T_DTBFB	*f;
	T_DISPHW	*hw = &d->hw;

	if ( k >= knl_dtb_fb_more_n ) {
		DLOG(DISP, (UB *)"disp: display %d: no simple-framebuffer node for it in the device tree\n", (INT)d->num);
		return FALSE;
	}
	f = &knl_dtb_fb_more[k];
	DLOG(DISP, (UB *)"disp: display %d: simple-framebuffer node %d: %d x %d, stride %d, %s, at %lx, %lx bytes\n",
		  (INT)d->num, k + 1, (INT)f->width, (INT)f->height, (INT)f->stride, f->format, f->pa, f->size);
	knl_memset(hw, 0, sizeof(*hw));
	if ( fb_of_node(f, hw) <= 0 || hw->bpp != 32 ) {
		DLOG(DISP, (UB *)"disp: display %d: the node's buffer is not one of four bytes a pixel this driver sends to\n",
			  (INT)d->num);
		return FALSE;
	}
	hw->via = "dtb (further)";
	return TRUE;
}

/* 2: the buffer GET_DISPLAY_SETTINGS names; its size answered in *p_w, *p_h even when it names none */
LOCAL BOOL buf_settings( FWDISP *d, UINT *p_w, UINT *p_h )
{
	T_DISPHW	*hw = &d->hw;
	INT		at;
	UD		bus;

	*p_w = *p_h = 0;
	mb_begin();
	mb[mb_at++] = TAG_GET_DISPLAY_SETTINGS;
	mb[mb_at++] = DSET_WORDS * 4;
	mb[mb_at++] = 4;
	at = mb_at;
	mb[mb_at++] = d->num;
	mb_at += DSET_WORDS - 1;
	if ( mb_call() < E_OK || !mb_answered(at) || ( mb[at - 1] & ~TAG_ANSWERED ) < DSET_WORDS * 4 ) {
		DLOG(DISP, (UB *)"disp: display %d: no settings answered (%08x)\n", (INT)d->num, mb[at - 1]);
		return FALSE;
	}
	bus = ( (UD)mb[at + 10] << 32 ) | mb[at + 9];
	DLOG(DISP, (UB *)"disp: display %d: settings: number %d, %d x %d, %d bpp, pitch %d, virtual %d x %d at %d, %d, "
		  "buffer %lx\n", (INT)d->num, (INT)mb[at], (INT)mb[at + 1], (INT)mb[at + 2], (INT)mb[at + 3],
		  (INT)mb[at + 4], (INT)mb[at + 5], (INT)mb[at + 6], (INT)mb[at + 7], (INT)mb[at + 8], bus);
	*p_w = mb[at + 1];
	*p_h = mb[at + 2];
	if ( mb[at] != d->num || ( bus & VC_ADDR_MASK ) == 0 || mb[at + 1] == 0 || mb[at + 2] == 0
	  || mb[at + 3] != 32 || mb[at + 4] < mb[at + 1] * 4 ) {
		return FALSE;
	}
	knl_memset(hw, 0, sizeof(*hw));
	hw->width = mb[at + 1];
	hw->height = mb[at + 2];
	hw->bpp = 32;
	hw->pitch = mb[at + 4];
	hw->fb_pa = bus & VC_ADDR_MASK;
	/* made by the same settings as the main screen's (framebuffer_depth, framebuffer_ignore_alpha) */
	hw->format = main_fmt;
	hw->alpha = main_alpha;
	hw->via = "mailbox (display settings)";
	return TRUE;
}

/* 3: a buffer asked for display d, of w x h when the settings said, else the size the firmware answers */
LOCAL BOOL buf_ask( FWDISP *d, UINT w, UINT h )
{
	T_DISPHW	*hw = &d->hw;
	ER		er;
	INT		r;

	er = fw_display(d->num);
	DLOG(DISP, (UB *)"disp: display %d: SET_DISPLAY_NUM answered %d (%08x %08x)\n", (INT)d->num, (INT)er,
		  mb[3], mb[5]);
	if ( er < E_OK ) {
		if ( er != E_NOSPT ) (void)fw_display(0);
		return FALSE;
	}
	fw_multi = TRUE;
	while ( w > CNF_DISP_MAX_W || h > CNF_DISP_MAX_H ) {
		w /= 2;
		h /= 2;
	}
	knl_memset(hw, 0, sizeof(*hw));
	force_w = w;
	force_h = h;
	r = from_mailbox(hw, 1);
	force_w = force_h = 0;
	er = fw_display(0);
	if ( er < E_OK ) {
		DLOG(DISP, (UB *)"disp: display %d: display 0 not chosen again (%d)\n", (INT)d->num, (INT)er);
	}
	if ( r <= 0 ) {
		return FALSE;
	}
	DLOG(DISP, (UB *)"disp: display %d: the firmware gave %d x %d, %d bpp, pitch %d, at %lx\n", (INT)d->num,
		  (INT)hw->width, (INT)hw->height, (INT)hw->bpp, (INT)hw->pitch, hw->fb_pa);
	if ( hw->bpp != 32 ) {
		DLOG(DISP, (UB *)"disp: display %d: not four bytes a pixel; not taken\n", (INT)d->num);
		return FALSE;
	}
	hw->via = "mailbox (display chosen)";
	return TRUE;
}

/* The made-up display: a buffer in memory, nothing behind it */
LOCAL BOOL buf_fake( FWDISP *d )
{
	T_DISPHW	*hw = &d->hw;
	UD		npages = ( (UD)FAKE_W * FAKE_H * 4 + PAGE_SIZE - 1 ) / PAGE_SIZE;
	void		*m = knl_vmap(npages, 0);

	if ( m == NULL ) {
		return FALSE;
	}
	knl_memset(m, 0, (SZ)( npages * PAGE_SIZE ));
	knl_memset(hw, 0, sizeof(*hw));
	hw->width = FAKE_W;
	hw->height = FAKE_H;
	hw->bpp = 32;
	hw->pitch = FAKE_W * 4;
	hw->format = main_fmt;
	hw->alpha = main_alpha;
	hw->fb_va = (UBINT)m;
	hw->pages = 1;
	hw->via = "memory (made up, tessronos.disp2=fake)";
	return TRUE;
}

/* The output's name: the connector's, as Linux names them, else the firmware's number */
LOCAL void name_of( FWDISP *d )
{
	CONST char	*s;
	INT		i;

	s = ( d->id == DISP_ID_HDMI0 ) ? "HDMI-A-1" : ( d->id == DISP_ID_HDMI1 ) ? "HDMI-A-2" : NULL;
	if ( s != NULL ) {
		for ( i = 0; s[i] != 0; i++ ) d->name[i] = s[i];
		d->name[i] = 0;
		d->ops.kind = DISP_CON_HDMI;
		return;
	}
	knl_memcpy(d->name, "Firmware-", 9);
	d->name[9] = (char)( '1' + ( d->num % 9 ) );
	d->name[10] = 0;
	d->ops.kind = DISP_CON_FIRMWARE;
}

/* How many further displays have a buffer to be shown from */
LOCAL INT fwd_n_ok( void )
{
	INT	k, n = 0;

	for ( k = 0; k < fwd_n; k++ ) {
		if ( fwd[k].ok ) n++;
	}
	return n;
}

/* ---------------------------------------------------------------- the report (make DLOG=disp) */

/*
 * Everything the firmware and the hardware say of the displays, written
 * on the console at start-up before a further display's buffer is looked
 * for ("boot") and again after ("after"), each line beginning
 * "disp: hw[...]": what is needed to tell, from one start of the
 * machine, why a display shows or does not, and what a driver of its
 * own would have to set. It only reads. A step that gets no answer is
 * written as such and the next is taken.
 *
 *   the firmware	the number of displays, and for each its id and its
 *			settings; the most pixel clock of each HDMI
 *			(GET_DISPLAY_CFG); the timing (GET_DISPLAY_TIMING)
 *			and the EDID of HDMI0 and HDMI1 by their ids, whether
 *			it counts them or not, which says whether it sees a
 *			display on the socket at all
 *   the device tree	the nodes the firmware may have changed: the
 *			framebuffer's, the firmware KMS's, HDMI1's and its
 *			PixelValve's status, and the simple-framebuffer nodes
 *   the scaler		the stepping, its control word, and for each channel
 *			its registers and, when it runs, the list it reads,
 *			the words holding a buffer's address marked
 *   the PixelValve	the timing it sends (active, front porch, sync,
 *   and HDMI core	back porch) and the hot plug line, of a socket only
 *			when the firmware counts its display and the channel
 *			feeding it runs: the registers of a socket it does
 *			not drive may have no clock, and a read of them
 *			stops the machine
 *
 * Nothing of it is compiled into a build without DLOG=disp (or all).
 */
#define TAG_GET_DISPLAY_TIMING	0x00040017U
#define TAG_GET_DISPLAY_CFG	0x00040018U
#define PV0_PA			0x107c410000ULL
#define PV1_PA			0x107c411000ULL
#define HDMI0_PA		0x107c701400ULL
#define HDMI1_PA		0x107c706400ULL
#define PV_CONTROL		0x00
#define PV_V_CONTROL		0x04
#define PV_HORZA		0x0c
#define PV_HORZB		0x10
#define PV_VERTA		0x14
#define PV_VERTB		0x18
#define PV_STAT			0x2c
#define HDMI_HORZA		0x0ec
#define HDMI_HORZB		0x0f0
#define HDMI_VERTA0		0x0f4
#define HDMI_VERTB0		0x0f8
#define HDMI_HOTPLUG		0x1c8
#define REPORT_DISPS		8	/* displays looked at, at most */

/* One tag of nval words of room, v0 in the first when nask is 1: where its answer starts in mb, or -1 */
LOCAL INT fw_ask( UW tag, INT nval, UW v0, INT nask )
{
	INT	at;

	mb_begin();
	mb[mb_at++] = tag;
	mb[mb_at++] = (UW)nval * 4;
	mb[mb_at++] = (UW)nask * 4;
	at = mb_at;
	mb[at] = v0;
	mb_at += nval;
	if ( mb_call() < E_OK || !mb_answered(at) ) {
		return -1;
	}
	return at;
}


/* The EDID of display id through the firmware, what it says written out */
LOCAL void report_edid( CONST char *when, CONST char *sock, UW id )
{
	FWDISP		d;
	UB		*buf;
	T_EDIDINFO	info;
	T_DISPMODE	*modes = NULL;
	INT		n, k, nm, at;

	at = fw_ask(TAG_GET_DISPLAY_TIMING, 9, id & 0xFF, 1);
	if ( at >= 0 && mb[at + 1] != 0 ) {
		DLOG(DISP, (UB *)"disp: hw[%s]: %s (id %d): timing %u kHz, vic %d; h %d %d %d %d, v %d %d %d %d, "
			  "%d Hz, flags %x\n", when, sock, (INT)id, mb[at + 1], (INT)( mb[at] >> 16 ),
			  (INT)( mb[at + 2] & 0xFFFF ), (INT)( mb[at + 2] >> 16 ), (INT)( mb[at + 3] & 0xFFFF ),
			  (INT)( mb[at + 3] >> 16 ), (INT)( mb[at + 4] >> 16 ), (INT)( mb[at + 5] & 0xFFFF ),
			  (INT)( mb[at + 5] >> 16 ), (INT)( mb[at + 6] & 0xFFFF ), (INT)( mb[at + 7] & 0xFFFF ),
			  mb[at + 8]);
	} else {
		DLOG(DISP, (UB *)"disp: hw[%s]: %s (id %d): no timing answered (%s)\n", when, sock, (INT)id,
			  ( at >= 0 ) ? "a clock of 0" : "no answer");
	}
	buf = (UB *)Kmalloc(4 * DISP_EDID_BLOCK);
	if ( buf == NULL ) {
		return;
	}
	knl_memset(&d, 0, sizeof(d));
	d.id = id;
	n = fw_edid(&d, buf, 4 * DISP_EDID_BLOCK);
	if ( n <= 0 ) {
		DLOG(DISP, (UB *)"disp: hw[%s]: %s (id %d): no EDID through the firmware\n", when, sock, (INT)id);
		Kfree(buf);
		return;
	}
	knl_memset(&info, 0, sizeof(info));
	nm = knl_edid_parse(buf, n, &info, &modes);
	DLOG(DISP, (UB *)"disp: hw[%s]: %s (id %d): EDID of %d bytes: %s \"%s\", product %04x, %d x %d mm, %s%s, "
		  "%d modes\n", when, sock, (INT)id, n, info.maker, info.model, (INT)info.product, (INT)info.mm_w,
		  (INT)info.mm_h, info.hdmi ? "HDMI" : "DVI", info.audio ? " with sound" : "", nm);
	for ( k = 0; k < nm && modes != NULL; k++ ) {
		if ( ( modes[k].flags & DISP_MODE_PREFERRED ) != 0 || k == 0 ) {
			DLOG(DISP, (UB *)"disp: hw[%s]: %s: %s mode %d x %d at %d Hz, %d kHz\n", when, sock,
				  ( modes[k].flags & DISP_MODE_PREFERRED ) ? "its own" : "the first", (INT)modes[k].hdisp,
				  (INT)modes[k].vdisp, (INT)modes[k].vrefresh, (INT)modes[k].clock_khz);
			if ( modes[k].flags & DISP_MODE_PREFERRED ) break;
		}
	}
	if ( modes != NULL ) {
		Kfree(modes);
	}
	Kfree(buf);
}

/* The status of a node of the device tree, as a string */
LOCAL CONST char *dt_status( CONST char *path )
{
	CONST UB	*v;
	INT		len;

	v = knl_dtb_prop(path, "status", &len);
	if ( v != NULL && len > 0 ) {
		return (CONST char *)v;
	}
	v = knl_dtb_prop(path, "compatible", &len);
	return ( v != NULL ) ? "no status (okay)" : "no node";
}

#ifdef RPI5
LOCAL UW rd_pa( UD pa )
{
	return *(volatile UW *)DEV_BASE(pa);
}

/* What buffer a word of a list holds the address of, if any */
LOCAL CONST char *addr_mark( UW v )
{
	INT	k;

	if ( v == 0 ) {
		return "";
	}
	if ( v == (UW)main_pa ) {
		return "<main";
	}
	if ( knl_fb_page2 != 0 && v == (UW)knl_fb_page2 ) {
		return "<page2";
	}
	for ( k = 0; k < fwd_n; k++ ) {
		if ( fwd[k].ok && fwd[k].hw.fb_pa != 0 && v == (UW)fwd[k].hw.fb_pa ) {
			return "<further";
		}
	}
	return "";
}

/* Channel c's registers and, when it runs, the list it reads */
LOCAL void report_chan( CONST char *when, INT c )
{
	UW		r[HC_N], s, v;
	UD		from, to, at, next;
	INT		k, n;
	volatile UW	*w = (volatile UW *)hvs_regs;

	for ( k = 0; k < HC_N; k++ ) {
		if ( !hvs_chan(c, k, &r[k]) ) {
			DLOG(DISP, (UB *)"disp: hw[%s]: hvs channel %d: the registers of stepping %02x are not known\n",
				  when, c, hvs_ver);
			return;
		}
	}
	s = r[HC_STATUS];
	DLOG(DISP, (UB *)"disp: hw[%s]: hvs channel %d: ctrl0 %08x (%s, width %d, lines %d), ctrl1 %08x, bgnd %08x, "
		  "lptrs %08x, cob %08x, status %08x (%s, line %d, frame %d), dl %08x\n", when, c,
		  r[HC_CTRL0], ( r[HC_CTRL0] & 0x80000000U ) ? "on" : "off", (INT)( ( r[HC_CTRL0] >> 16 ) & 0x1FFF ),
		  (INT)( r[HC_CTRL0] & 0x1FFF ), r[HC_CTRL1], r[HC_BGND], r[HC_LPTRS], r[HC_COB], s,
		  ( HVS_ST_MODE(s) == 0 ) ? "off" : ( HVS_ST_MODE(s) == 1 ) ? "starting" : ( HVS_ST_MODE(s) == 2 ) ? "running"
		  : "at the end of a frame", (INT)( s & 0x1FFF ), (INT)( ( s >> 16 ) & 0x3F ), r[HC_DL]);
	if ( HVS_ST_MODE(s) == 0 ) {
		return;
	}
	hvs_lists(&from, &to);
	at = from + ( r[HC_DL] & 0xFFF );
	next = at;
	DLOG(DISP, (UB *)"disp: hw[%s]: hvs channel %d: list at word %lx:", when, c, at - from);
	for ( n = 0; at < to && n < HVS_LIST_MAX; at++, n++ ) {
		v = w[at];
		DLOG(DISP, (UB *)"%s%08x%s", ( n % 8 == 0 ) ? "\n disp:   " : " ", v, addr_mark(v));
		if ( at == next ) {
			if ( ( v & HVS_CTL0_END ) != 0 ) {
				break;
			}
			if ( HVS_CTL0_SIZE(v) == 0 ) {
				DLOG(DISP, (UB *)" (an entry of no words)");
				break;
			}
			next = at + HVS_CTL0_SIZE(v);
		}
	}
	DLOG(DISP, (UB *)"\n");
}

/* The PixelValve and HDMI core of socket h, only when the firmware drives it and its channel runs */
LOCAL void report_socket( CONST char *when, INT h, BOOL driven )
{
	UD	pv = ( h == 0 ) ? PV0_PA : PV1_PA;
	UD	core = ( h == 0 ) ? HDMI0_PA : HDMI1_PA;
	UW	s = 0, a, b, va, vb, hp;

	if ( !driven ) {
		DLOG(DISP, (UB *)"disp: hw[%s]: HDMI%d: the firmware does not count its display; its registers are "
			  "not read\n", when, h);
		return;
	}
	if ( !hvs_chan(h, HC_STATUS, &s) || HVS_ST_MODE(s) != HVS_ST_RUN ) {
		DLOG(DISP, (UB *)"disp: hw[%s]: HDMI%d: the scaler's channel %d does not run (%08x); its registers are "
			  "not read\n", when, h, h, s);
		return;
	}
	/* written first, so that a read that stops the machine is told by the last line on the console */
	DLOG(DISP, (UB *)"disp: hw[%s]: HDMI%d: the firmware drives it and channel %d runs; reading its pixelvalve "
		  "at %lx and core at %lx\n", when, h, h, pv, core);
	a = rd_pa(pv + PV_HORZA);
	b = rd_pa(pv + PV_HORZB);
	va = rd_pa(pv + PV_VERTA);
	vb = rd_pa(pv + PV_VERTB);
	DLOG(DISP, (UB *)"disp: hw[%s]: HDMI%d: pixelvalve: control %08x, v_control %08x, stat %08x; "
		  "h active %d, front %d, sync %d, back %d; v active %d, front %d, sync %d, back %d\n", when, h,
		  rd_pa(pv + PV_CONTROL), rd_pa(pv + PV_V_CONTROL), rd_pa(pv + PV_STAT),
		  (INT)( b & 0xFFFF ), (INT)( b >> 16 ), (INT)( a & 0xFFFF ), (INT)( a >> 16 ),
		  (INT)( vb & 0xFFFF ), (INT)( vb >> 16 ), (INT)( va & 0xFFFF ), (INT)( va >> 16 ));
	hp = rd_pa(core + HDMI_HOTPLUG);
	DLOG(DISP, (UB *)"disp: hw[%s]: HDMI%d: core: hotplug %08x (%s), horza %08x, horzb %08x, verta0 %08x, "
		  "vertb0 %08x\n", when, h, hp, ( hp & 1 ) ? "in" : "out", rd_pa(core + HDMI_HORZA),
		  rd_pa(core + HDMI_HORZB), rd_pa(core + HDMI_VERTA0), rd_pa(core + HDMI_VERTB0));
}
#endif /* RPI5 */

LOCAL void hw_report( CONST char *when )
{
	UW	n = 0, k, id;
	INT	at, i;
	BOOL	driven[2] = { FALSE, FALSE };

	if ( !DLOG_ON(DISP) ) {
		return;
	}

	/* the firmware */
	at = fw_ask(TAG_GET_NUM_DISPLAYS, 1, 0, 0);
	n = ( at >= 0 ) ? mb[at] : 0;
	DLOG(DISP, (UB *)"disp: hw[%s]: firmware: %s %d display%s\n", when,
		  ( at >= 0 ) ? "GET_NUM_DISPLAYS answered" : "GET_NUM_DISPLAYS not answered;", (INT)n,
		  ( n == 1 ) ? "" : "s");
	at = fw_ask(TAG_GET_DISPLAY_CFG, 2, 0, 0);
	if ( at >= 0 ) {
		DLOG(DISP, (UB *)"disp: hw[%s]: firmware: most pixel clock %u Hz (HDMI0), %u Hz (HDMI1)\n", when,
			  mb[at], mb[at + 1]);
	} else {
		DLOG(DISP, (UB *)"disp: hw[%s]: firmware: GET_DISPLAY_CFG not answered\n", when);
	}
	for ( k = 0; k < n && k < REPORT_DISPS; k++ ) {
		at = fw_ask(TAG_GET_DISPLAY_ID, 1, k, 1);
		id = ( at >= 0 ) ? mb[at] : ~0U;
		if ( id == DISP_ID_HDMI0 ) driven[0] = TRUE;
		if ( id == DISP_ID_HDMI1 ) driven[1] = TRUE;
		at = fw_ask(TAG_GET_DISPLAY_SETTINGS, DSET_WORDS, k, 1);
		if ( at >= 0 ) {
			DLOG(DISP, (UB *)"disp: hw[%s]: display %d: id %d (%s); settings %d x %d, %d bpp, pitch %d, "
				  "virtual %d x %d at %d, %d, buffer %lx\n", when, (INT)k, (INT)id,
				  ( id == DISP_ID_HDMI0 ) ? "HDMI0" : ( id == DISP_ID_HDMI1 ) ? "HDMI1" : "other",
				  (INT)mb[at + 1], (INT)mb[at + 2], (INT)mb[at + 3], (INT)mb[at + 4], (INT)mb[at + 5],
				  (INT)mb[at + 6], (INT)mb[at + 7], (INT)mb[at + 8], ( (UD)mb[at + 10] << 32 ) | mb[at + 9]);
		} else {
			DLOG(DISP, (UB *)"disp: hw[%s]: display %d: id %d; settings not answered\n", when, (INT)k,
				  (INT)id);
		}
	}
	report_edid(when, "HDMI0", DISP_ID_HDMI0);
	report_edid(when, "HDMI1", DISP_ID_HDMI1);

	/* the device tree */
	DLOG(DISP, (UB *)"disp: hw[%s]: device tree: fb %s; firmwarekms %s; hdmi1 %s; pixelvalve1 %s; hvs %s; "
		  "simple-framebuffer nodes: %s and %d more\n", when, dt_status("/soc@107c000000/fb"),
		  dt_status("/firmwarekms"), dt_status("/soc@107c000000/hdmi@7c706400"),
		  dt_status("/soc@107c000000/pixelvalve@7c411000"), dt_status("/hvs@107c580000"),
		  ( knl_dtb_fb.size != 0 ) ? "the main one" : "none", knl_dtb_fb_more_n);
	for ( i = 0; i < knl_dtb_fb_more_n; i++ ) {
		DLOG(DISP, (UB *)"disp: hw[%s]: simple-framebuffer %d: %d x %d, stride %d, %s, at %lx\n", when, i + 1,
			  (INT)knl_dtb_fb_more[i].width, (INT)knl_dtb_fb_more[i].height, (INT)knl_dtb_fb_more[i].stride,
			  knl_dtb_fb_more[i].format, knl_dtb_fb_more[i].pa);
	}

#ifdef RPI5
	/* the scaler, the PixelValves and the HDMI cores */
	if ( hvs_regs == 0 ) {
		DLOG(DISP, (UB *)"disp: hw[%s]: hvs: not looked at (no node)\n", when);
		return;
	}
	DLOG(DISP, (UB *)"disp: hw[%s]: hvs: stepping %02x, control %08x (channel 1 to output %d), main buffer %lx, "
		  "second page %lx\n", when, hvs_ver, ((volatile UW *)hvs_regs)[HVS_CONTROL / 4],
		  (INT)( ( ((volatile UW *)hvs_regs)[HVS_CONTROL / 4] >> 12 ) & 3 ), main_pa, knl_fb_page2);
	for ( i = 0; i < HVS_CHANS; i++ ) {
		report_chan(when, i);
	}
	report_socket(when, 0, driven[0]);
	report_socket(when, 1, driven[1]);
#else
	(void)driven;
#endif
}

LOCAL BOOL scan_asked;			/* a buffer was asked of the firmware for a further display */
LOCAL void scan_more( INT mode );

/*
 * Every display besides the main one looked at once, its buffer found and
 * mapped; with the report around it, and the main screen's flip made to
 * follow what the firmware did to the scaler's lists when it was asked
 */
LOCAL void fw_scan( void )
{
	UB	v[12];
	INT	mode = D2_ALL;

	fwd_scanned = TRUE;
	if ( knl_bootarg(knl_bootargs, "tessronos.disp2", v, sizeof(v)) ) {
		mode = same(v, "off") ? D2_OFF : same(v, "passive") ? D2_PASSIVE : same(v, "fake") ? D2_FAKE : D2_ALL;
	}
	DLOG(DISP, (UB *)"disp: displays: tessronos.disp2=%s\n", ( mode == D2_OFF ) ? "off" : ( mode == D2_PASSIVE )
		  ? "passive" : ( mode == D2_FAKE ) ? "fake" : "all (the default)");
	hw_report("boot");
	scan_asked = FALSE;
	if ( mode == D2_OFF ) {
		DLOG(DISP, (UB *)"disp: displays: further ones not looked for (tessronos.disp2=off)\n");
	} else {
		scan_more(mode);
	}
#if HVS_PAGES
	if ( scan_asked ) {
		hvs_refind();
	}
#endif
	hw_report("after");
	DLOG(DISP, (UB *)"disp: displays: %d further display%s taken\n", fwd_n_ok(), ( fwd_n_ok() == 1 ) ? "" : "s");
}

LOCAL void scan_more( INT mode )
{
	UW	n = 0, k;
	INT	node = 0;
	ER	er;

	er = fw_word(TAG_GET_NUM_DISPLAYS, 0, &n);
	DLOG(DISP, (UB *)"disp: displays: GET_NUM_DISPLAYS answered %d, %d display%s; %d further simple-framebuffer "
		  "node%s in the device tree\n", (INT)er, (INT)n, ( n == 1 ) ? "" : "s", knl_dtb_fb_more_n,
		  ( knl_dtb_fb_more_n == 1 ) ? "" : "s");
	if ( er < E_OK ) {
		n = 0;
	}
	if ( mode == D2_FAKE && n < 2 ) {
		n = 2;
	}
	if ( n < 2 || n > 64 ) {
		return;
	}
	fwd = (FWDISP *)Kmalloc(sizeof(FWDISP) * (SZ)( n - 1 ));
	if ( fwd == NULL ) {
		DLOG(DISP, (UB *)"disp: displays: no room to keep %d\n", (INT)n);
		return;
	}
	knl_memset(fwd, 0, sizeof(FWDISP) * (SZ)( n - 1 ));
	fwd_n = (INT)n - 1;
	for ( k = 1; k < n; k++ ) {
		FWDISP	*d = &fwd[k - 1];
		UINT	sw = 0, sh = 0;
		BOOL	got;

		d->num = k;
		if ( fw_word(TAG_GET_DISPLAY_ID, k, &d->id) < E_OK ) {
			d->id = ~0U;
		}
		name_of(d);
		DLOG(DISP, (UB *)"disp: display %d: id %d (%s)\n", (INT)k, (INT)d->id, d->name);
		if ( mode == D2_FAKE ) {
			got = buf_fake(d);
			d->ok = got;
		} else {
			got = buf_node(d, node);
			if ( got ) node++;
			if ( !got ) got = buf_settings(d, &sw, &sh);
			if ( !got && mode == D2_ALL ) {
				scan_asked = TRUE;
				got = buf_ask(d, sw, sh);
			}
			if ( got && !clear_of_main(d->hw.fb_pa, (UD)d->hw.pitch * d->hw.height) ) {
				DLOG(DISP, (UB *)"disp: display %d: its buffer at %lx is the main screen's; not taken\n",
					  (INT)k, d->hw.fb_pa);
				got = FALSE;
			}
			if ( got ) {
				d->hw.pages = 1;
				d->ok = (BOOL)( map_fb(&d->hw) > 0 );
			}
		}
		if ( !d->ok ) {
			DLOG(DISP, (UB *)"disp: display %d: no buffer it can be shown from; left out\n", (INT)k);
			continue;
		}
		d->ops.name = d->name;
		d->ops.detect = fw_detect;
		d->ops.get_edid = ( mode == D2_FAKE ) ? NULL : fw_edid;
		d->ops.ctx = d;
		d->hw.out = &d->ops;
		DLOG(DISP, (UB *)"disp: display %d: %s, %d x %d, pitch %d, at %lx (va %lx), via %s\n", (INT)k, d->name,
			  (INT)d->hw.width, (INT)d->hw.height, (INT)d->hw.pitch, d->hw.fb_pa, d->hw.fb_va, d->hw.via);
	}
}

EXPORT INT knl_disp_hw_more( INT i, UINT main_w, UINT main_h, T_DISPHW *hw, INT *p_side, INT *p_offset )
{
	INT	k;

	(void)main_w; (void)main_h;
	if ( hw == NULL || i < 0 ) {
		return 0;
	}
	if ( !fwd_scanned ) {
		fw_scan();
	}
	for ( k = 0; k < fwd_n; k++ ) {
		if ( fwd[k].ok && i-- == 0 ) {
			*hw = fwd[k].hw;
			*p_side = DISP_SIDE_RIGHT;
			*p_offset = 0;
			return 1;
		}
	}
	return 0;
}

#endif /* RPI_VCFW */
