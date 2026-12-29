/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	ktest_v8_page.c
 *	Pages drawn and their scripts run by Blink: images, workers,
 *	iframes, WebAssembly and the interfaces of the web platform that
 *	have no file of their own here.
 */

#include "ktest_v8_int.h"

#define BIG_ROWS	3000		/* rows of the large page of test_blink_mem */
/*
 * The page of test_blink: a style sheet of its own and one it links, a
 * box placed by its style, four images (PNG, JPEG, GIF and WebP, each 16
 * by 16 pixels of one colour, shown 64 by 64), and a script that names
 * the page and adds to it, and a canvas a second script fills with its 2D
 * context. What is drawn and the title the page ends with show that the
 * sheet and the images were fetched, decoded and drawn and the scripts
 * run.
 */
LOCAL CONST char page_blink[] =
	"<!DOCTYPE html><html><head><title>before</title>"
	"<link rel=\"stylesheet\" href=\"/b.css\">"
	"<style>#box{position:absolute;left:40px;top:150px;width:200px;height:100px;"
	"background:rgb(0,192,0)}</style></head><body>"
	"<h1>Blink の試験</h1><p id=\"p\">段落の文。</p><div id=\"box\"></div>"
	"<img src=\"/i.png\" width=64 height=64 style=\"position:absolute;left:300px;top:150px\">"
	"<img src=\"/i.jpg\" width=64 height=64 style=\"position:absolute;left:380px;top:150px\">"
	"<img src=\"/i.gif\" width=64 height=64 style=\"position:absolute;left:460px;top:150px\">"
	"<img src=\"/i.webp\" width=64 height=64 style=\"position:absolute;left:540px;top:150px\">"
	"<script>document.cookie = 'j=2'; localStorage.setItem('s', 'L' + localStorage.length);"
	"document.title = 'JS ' + (6 * 7) + ' ' + document.cookie + ' ' + localStorage.getItem('s');"
	"var d = document.createElement('div'); d.textContent = 'スクリプトが作った';"
	"document.body.appendChild(d);</script>"
	"<canvas id=\"c\" width=64 height=64 style=\"position:absolute;left:620px;top:150px\"></canvas>"
	"<script>var g = document.getElementById('c').getContext('2d');"
	"g.fillStyle = 'rgb(250,160,0)'; g.fillRect(0, 0, 64, 64);</script></body></html>";
LOCAL CONST char page_blink_css[] =
	"body { background: rgb(240, 240, 255); } h1 { color: rgb(200, 0, 0); }";

/* The images of the page, made each of one colour */
/* png, 83 bytes */
LOCAL CONST UB img_png[] = {
	0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
	0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x10, 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x91, 0x68,
	0x36, 0x00, 0x00, 0x00, 0x1a, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0x64, 0x60, 0x38, 0xc1,
	0x40, 0x0a, 0x60, 0x62, 0x20, 0x11, 0x8c, 0x6a, 0x18, 0xd5, 0x30, 0x74, 0x34, 0x00, 0x00, 0x96,
	0x56, 0x00, 0xe8, 0x3d, 0xda, 0x78, 0xd3, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
	0x42, 0x60, 0x82,
};
/* jpg, 635 bytes */
LOCAL CONST UB img_jpg[] = {
	0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
	0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01, 0x02,
	0x01, 0x01, 0x01, 0x02, 0x02, 0x02, 0x02, 0x02, 0x04, 0x03, 0x02, 0x02, 0x02, 0x02, 0x05, 0x04,
	0x04, 0x03, 0x04, 0x06, 0x05, 0x06, 0x06, 0x06, 0x05, 0x06, 0x06, 0x06, 0x07, 0x09, 0x08, 0x06,
	0x07, 0x09, 0x07, 0x06, 0x06, 0x08, 0x0b, 0x08, 0x09, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x06, 0x08,
	0x0b, 0x0c, 0x0b, 0x0a, 0x0c, 0x09, 0x0a, 0x0a, 0x0a, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x02, 0x02,
	0x02, 0x02, 0x02, 0x02, 0x05, 0x03, 0x03, 0x05, 0x0a, 0x07, 0x06, 0x07, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0xff, 0xc0,
	0x00, 0x11, 0x08, 0x00, 0x10, 0x00, 0x10, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11,
	0x01, 0xff, 0xc4, 0x00, 0x1f, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
	0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05,
	0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7d, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21,
	0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23,
	0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17,
	0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a,
	0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a,
	0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
	0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
	0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7,
	0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5,
	0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1,
	0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xc4, 0x00, 0x1f, 0x01, 0x00, 0x03,
	0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
	0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x11, 0x00,
	0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00, 0x01, 0x02, 0x77, 0x00,
	0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13,
	0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15,
	0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27,
	0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
	0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
	0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88,
	0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6,
	0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4,
	0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2,
	0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9,
	0xfa, 0xff, 0xda, 0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xe5,
	0xe8, 0xa2, 0x8a, 0xff, 0x00, 0x3c, 0xcf, 0xee, 0x83, 0xff, 0xd9,
};
/* gif, 68 bytes */
LOCAL CONST UB img_gif[] = {
	0x47, 0x49, 0x46, 0x38, 0x37, 0x61, 0x10, 0x00, 0x10, 0x00, 0x81, 0x00, 0x00, 0xc8, 0x00, 0xc8,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
	0x10, 0x00, 0x40, 0x08, 0x1d, 0x00, 0x01, 0x08, 0x1c, 0x48, 0xb0, 0xa0, 0xc1, 0x83, 0x08, 0x13,
	0x2a, 0x5c, 0xc8, 0xb0, 0xa1, 0xc3, 0x87, 0x10, 0x23, 0x4a, 0x9c, 0x48, 0xb1, 0xa2, 0xc5, 0x81,
	0x01, 0x01, 0x00, 0x3b,
};
/* webp, 36 bytes */
LOCAL CONST UB img_webp[] = {
	0x52, 0x49, 0x46, 0x46, 0x1c, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x4c,
	0x10, 0x00, 0x00, 0x00, 0x2f, 0x0f, 0xc0, 0x03, 0x00, 0x07, 0x50, 0xd0, 0x28, 0x68, 0xff, 0x03,
	0x11, 0xd1, 0xff, 0x00,
};

/*
 * The large image of test_blink_image: a BMP of BIG_W by BIG_H, its left
 * half red (BIG_LEFT) and its right half blue (BIG_RIGHT), 24 bits a
 * pixel, made row by row as it is sent
 */
#define BIG_W		2000
#define BIG_H		1000
#define BIG_LEFT	0xC80000
#define BIG_RIGHT	0x0000C8

LOCAL UB	big_row[BIG_W * 3];

LOCAL void put_le( UB *p, UW v, INT n )
{
	INT	i;

	for ( i = 0; i < n; i++ ) p[i] = (UB)( v >> ( 8 * i ) );
}

LOCAL void srv_big_bmp( CONST SRV_REQ *r )
{
	INT	s = r->s;
	UB	h[54];
	char	num[16];
	UW	size = 54 + BIG_W * 3 * BIG_H;
	INT	x, y;

	knl_memset(h, 0, sizeof(h));
	h[0] = 'B';
	h[1] = 'M';
	put_le(h + 2, size, 4);
	put_le(h + 10, 54, 4);
	put_le(h + 14, 40, 4);
	put_le(h + 18, BIG_W, 4);
	put_le(h + 22, BIG_H, 4);
	put_le(h + 26, 1, 2);
	put_le(h + 28, 24, 2);
	put_le(h + 34, BIG_W * 3 * BIG_H, 4);
	for ( x = 0; x < BIG_W; x++ ) {
		UW c = ( x < BIG_W / 2 ) ? BIG_LEFT : BIG_RIGHT;

		big_row[x * 3] = (UB)c;			/* blue, green, red */
		big_row[x * 3 + 1] = (UB)( c >> 8 );
		big_row[x * 3 + 2] = (UB)( c >> 16 );
	}
	srv_put(s, "HTTP/1.1 200 OK\r\nContent-Type: image/bmp\r\nContent-Length: ");
	srv_num(num, size, 10);
	srv_put(s, num);
	srv_put(s, "\r\nConnection: close\r\n\r\n");
	(void)so_send(s, h, sizeof(h), 0);
	for ( y = 0; y < BIG_H; y++ ) {
		if ( so_send(s, big_row, sizeof(big_row), 0) < 0 ) break;
	}
}

/*
 * The page of test_blink_wasm: a WebAssembly module (the one of
 * tests/uprog/v8prog.cc) compiled from bytes in the script and run --
 * add(a, b); call(i), an entry of a table of two functions (42 and 7);
 * mem(x), which stores x at 8 in the memory and gives back what is there
 * plus 1; sum(n), a loop adding n numbers; an entry outside the table
 * traps -- then the same module fetched from "/t.wasm" and compiled as it
 * comes (instantiateStreaming). The title says what came out.
 */
#define WASM_BYTES \
	"0x00,0x61,0x73,0x6d,0x01,0x00,0x00,0x00," \
	"0x01,0x10,0x03,0x60,0x02,0x7f,0x7f,0x01,0x7f,0x60,0x00,0x01,0x7f,0x60,0x01,0x7f,0x01,0x7f," \
	"0x03,0x07,0x06,0x00,0x01,0x01,0x02,0x02,0x02," \
	"0x04,0x04,0x01,0x70,0x00,0x02," \
	"0x05,0x03,0x01,0x00,0x01," \
	"0x07,0x23,0x05,0x03,0x61,0x64,0x64,0x00,0x00,0x04,0x63,0x61,0x6c,0x6c,0x00,0x03," \
	"0x03,0x6d,0x65,0x6d,0x00,0x04,0x06,0x6d,0x65,0x6d,0x6f,0x72,0x79,0x02,0x00," \
	"0x03,0x73,0x75,0x6d,0x00,0x05," \
	"0x09,0x08,0x01,0x00,0x41,0x00,0x0b,0x02,0x01,0x02," \
	"0x0a,0x4f,0x06," \
	"0x07,0x00,0x20,0x00,0x20,0x01,0x6a,0x0b," \
	"0x04,0x00,0x41,0x2a,0x0b," \
	"0x04,0x00,0x41,0x07,0x0b," \
	"0x07,0x00,0x20,0x00,0x11,0x01,0x00,0x0b," \
	"0x11,0x00,0x41,0x08,0x20,0x00,0x36,0x02,0x00,0x41,0x08,0x28,0x02,0x00,0x41,0x01,0x6a,0x0b," \
	"0x21,0x01,0x01,0x7f,0x02,0x40,0x03,0x40,0x20,0x00,0x45,0x0d,0x01,0x20,0x01,0x20,0x00," \
	"0x6a,0x21,0x01,0x20,0x00,0x41,0x01,0x6b,0x21,0x00,0x0c,0x00,0x0b,0x0b,0x20,0x01,0x0b"
LOCAL CONST UB wasm_bin[] = {
	0x00,0x61,0x73,0x6d,0x01,0x00,0x00,0x00,
	0x01,0x10,0x03,0x60,0x02,0x7f,0x7f,0x01,0x7f,0x60,0x00,0x01,0x7f,0x60,0x01,0x7f,0x01,0x7f,
	0x03,0x07,0x06,0x00,0x01,0x01,0x02,0x02,0x02,
	0x04,0x04,0x01,0x70,0x00,0x02,
	0x05,0x03,0x01,0x00,0x01,
	0x07,0x23,0x05,0x03,0x61,0x64,0x64,0x00,0x00,0x04,0x63,0x61,0x6c,0x6c,0x00,0x03,
	0x03,0x6d,0x65,0x6d,0x00,0x04,0x06,0x6d,0x65,0x6d,0x6f,0x72,0x79,0x02,0x00,
	0x03,0x73,0x75,0x6d,0x00,0x05,
	0x09,0x08,0x01,0x00,0x41,0x00,0x0b,0x02,0x01,0x02,
	0x0a,0x4f,0x06,
	0x07,0x00,0x20,0x00,0x20,0x01,0x6a,0x0b,
	0x04,0x00,0x41,0x2a,0x0b,
	0x04,0x00,0x41,0x07,0x0b,
	0x07,0x00,0x20,0x00,0x11,0x01,0x00,0x0b,
	0x11,0x00,0x41,0x08,0x20,0x00,0x36,0x02,0x00,0x41,0x08,0x28,0x02,0x00,0x41,0x01,0x6a,0x0b,
	0x21,0x01,0x01,0x7f,0x02,0x40,0x03,0x40,0x20,0x00,0x45,0x0d,0x01,0x20,0x01,0x20,0x00,
	0x6a,0x21,0x01,0x20,0x00,0x41,0x01,0x6b,0x21,0x00,0x0c,0x00,0x0b,0x0b,0x20,0x01,0x0b,
};
/* A module whose ld(a) loads the word at a of its one page of memory */
#define WASM_OOB \
	"0x00,0x61,0x73,0x6d,0x01,0x00,0x00,0x00,0x01,0x06,0x01,0x60,0x01,0x7f,0x01,0x7f," \
	"0x03,0x02,0x01,0x00,0x05,0x03,0x01,0x00,0x01,0x07,0x06,0x01,0x02,0x6c,0x64,0x00,0x00," \
	"0x0a,0x09,0x01,0x07,0x00,0x20,0x00,0x28,0x02,0x00,0x0b"

LOCAL CONST char page_wasm[] =
	"<!DOCTYPE html><html><head><title>wasm</title></head><body><script>"
	"var r = [typeof WebAssembly];"
	"WebAssembly.instantiate(new Uint8Array([" WASM_BYTES "])).then(function (m) {"
	" var e = m.instance.exports, trap = 'none';"
	" try { e.call(5); } catch (x) { trap = x instanceof WebAssembly.RuntimeError ? 'trap' : 'other'; }"
	" r.push(e.add(20, 22), e.call(0), e.call(1), e.mem(41), new Uint32Array(e.memory.buffer)[2],"
	" e.sum(100000), trap);"
	" return WebAssembly.instantiate(new Uint8Array([" WASM_OOB "]));"
	"}).then(function (m) { var ld = m.instance.exports.ld, o = [];"
	" [0, 65532, 65536, 2147483647].forEach(function (a) { try { o.push(ld(a)); }"
	"  catch (x) { o.push(x instanceof WebAssembly.RuntimeError ? 'trap' : 'other'); } });"
	" r.push('oob' + o.join(','));"
	" return WebAssembly.instantiateStreaming(fetch('/t.wasm'));"
	"}).then(function (m) { r.push('s' + m.instance.exports.add(1, 2)); document.title = r.join(' '); },"
	" function (x) { document.title = r.join(' ') + ' error ' + x; });"
	"setTimeout(function () { if (document.title == 'wasm') document.title = r.join(' ') + ' pending'; }, 4000);"
	"</script></body></html>";

/*
 * The page of test_blink_worker: a dedicated worker made from a Blob's
 * URL (revoked as soon as the worker is made), which loads "/wk.js" with
 * importScripts by its whole URL (a blob: URL is no base for a relative
 * one), is sent an ArrayBuffer transferred with postMessage and the
 * blob: URL of a second Blob, adds the buffer's bytes, reads the
 * second Blob with fetch and sends back what it found. The page itself
 * reads a Blob (text()), a slice of one, a blob: URL with fetch, and a
 * response's body as a Blob (blob()). The title says what came out.
 */
LOCAL CONST char page_worker[] =
	"<!DOCTYPE html><html><head><title>worker</title></head><body><script>"
	"var r = [];"
	"function done() { document.title = 'wk ' + r.join(' '); }"
	"var src = \"importScripts('\" + location.origin + \"/wk.js');\" +"
	" \"onmessage = function (e) {\" +"
	" \" var a = new Uint8Array(e.data.buf), s = 0;\" +"
	" \" for (var i = 0; i < a.length; i++) s += a[i];\" +"
	" \" fetch(e.data.url).then(function (x) { return x.text(); }).then(function (t) {\" +"
	" \"  postMessage({ sum: s, len: a.length, lib: libValue(), text: t });\" +"
	" \" }, function (x) { postMessage({ sum: s, len: a.length, lib: libValue(), text: 'nofetch' }); });\" +"
	" \"};\";"
	"var wurl = URL.createObjectURL(new Blob([src], { type: 'text/javascript' }));"
	"var w = new Worker(wurl);"
	"URL.revokeObjectURL(wurl);"
	"var burl = URL.createObjectURL(new Blob(['blobtext']));"
	"var buf = new Uint8Array([1, 2, 3, 4]).buffer;"
	"w.onerror = function (e) { r.push('error'); done(); };"
	"w.onmessage = function (e) {"
	" r.push(e.data.sum, e.data.len, buf.byteLength, e.data.lib, e.data.text);"
	" new Blob(['abc']).text().then(function (t) {"
	"  r.push(t);"
	"  return new Blob(['hello world']).slice(6).text();"
	" }).then(function (t) {"
	"  r.push(t);"
	"  return fetch(burl).then(function (x) { return x.text(); });"
	" }).then(function (t) {"
	"  r.push(t);"
	"  return fetch('/wk.js').then(function (x) { return x.blob(); }).then(function (b) { return b.text(); });"
	" }).then(function (t) { r.push(t.slice(0, 8)); done(); },"
	" function (x) { r.push('failed ' + x); done(); });"
	"};"
	"w.postMessage({ buf: buf, url: burl }, [buf]);"
	"setTimeout(function () { if (document.title == 'worker') { r.push('pending'); done(); } }, 8000);"
	"</script></body></html>";

/* The script the worker of test_blink_worker loads */
LOCAL CONST char script_worker[] = "function libValue() { return 'lib7'; }\n";

/*
 * The pages of test_blink_iframe: two iframes, "/ifc" (red, its title
 * "child") and one made from its srcdoc (blue); each posts a message to
 * the page, and the page reads the first one's title through its
 * document once it has loaded. The title sorts what came.
 */
LOCAL CONST char page_iframe[] =
	"<!DOCTYPE html><html><head><title>iframe</title></head><body style=\"margin:0\">"
	"<iframe id=\"a\" src=\"/ifc\" style=\"position:absolute;left:0;top:0;width:200px;height:100px;border:0\"></iframe>"
	"<iframe id=\"b\" srcdoc=\"&lt;body style='margin:0;background:rgb(0,0,200)'&gt;"
	"&lt;script&gt;parent.postMessage('sd', '*')&lt;/script&gt;\""
	" style=\"position:absolute;left:220px;top:0;width:200px;height:100px;border:0\"></iframe>"
	"<script>var r = [];"
	"function fin() { if (r.length >= 3) document.title = 'if ' + r.sort().join(' '); }"
	"window.onmessage = function (e) { r.push(e.data); fin(); };"
	"document.getElementById('a').onload = function () { r.push(this.contentDocument.title); fin(); };"
	"setTimeout(function () { if (document.title == 'iframe') document.title = 'if ' + r.join(' ') + ' pending'; }, 8000);"
	"</script></body></html>";
LOCAL CONST char page_iframe_child[] =
	"<!DOCTYPE html><html><head><title>child</title></head>"
	"<body style=\"margin:0;background:rgb(200,0,0)\"><script>parent.postMessage('cm', '*')</script></body></html>";

/*
 * The pages of test_blink_shared: two SharedWorkers of "/sw.js" with the
 * same name are one worker, which numbers its connections and answers
 * each message on a port with the message and the number of that port's
 * connection.
 */
LOCAL CONST char page_shared[] =
	"<!DOCTYPE html><html><head><title>sw</title></head><body><script>var r = [], got = 0;"
	"function done() { document.title = 'sw ' + r.join(' '); }"
	"var w1 = new SharedWorker('/sw.js', 'n'), w2 = new SharedWorker('/sw.js', 'n');"
	"w1.onerror = function () { r.push('error'); done(); };"
	"function on(e) { r.push(e.data); if (++got == 2) { r.sort(); done(); } }"
	"w1.port.onmessage = on; w2.port.onmessage = on;"
	"w1.port.postMessage('a'); w2.port.postMessage('b');"
	"setTimeout(function () { if (document.title == 'sw') { r.push('pending'); done(); } }, 8000);"
	"</script></body></html>";

LOCAL CONST char script_shared[] =
	"var n = 0;"
	"onconnect = function (e) { var p = e.ports[0], my = ++n;"
	" p.onmessage = function (m) { p.postMessage(m.data + ':' + my); }; };";

/*
 * The page of test_blink_session: a media session that says what it
 * plays and takes play, pause, the next and the previous track and stop;
 * the title lists the actions it was told.
 */
LOCAL CONST char page_session[] =
	"<!DOCTYPE html><html><head><title>ms</title></head><body><script>var got = [];"
	"navigator.mediaSession.metadata = new MediaMetadata({ title: 'Song A', artist: 'Band' });"
	"navigator.mediaSession.playbackState = 'paused';"
	"['play', 'pause', 'nexttrack', 'previoustrack', 'stop'].forEach(function (a) {"
	" navigator.mediaSession.setActionHandler(a, function (d) {"
	"  got.push(d.action); document.title = 'ms ' + got.join(' '); }); });"
	"document.title = 'ms ready ' + navigator.mediaSession.metadata.title;"
	"</script></body></html>";

/*
 * The pages of test_blink_owl: a dedicated worker draws with WebGL on an
 * OffscreenCanvas of its own (cleared red, one pixel read back), and the
 * page's long animation frames are watched: a callback of
 * requestAnimationFrame and a timer's task that each keep the page's
 * thread for 120 ms.
 */
LOCAL CONST char page_owl[] =
	"<!DOCTYPE html><html><head><title>owl</title></head><body><script>var r = {};"
	"function done() { document.title = 'owl ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"function busy() { var t = performance.now(); while (performance.now() - t < 120); }"
	"r.sup = PerformanceObserver.supportedEntryTypes.indexOf('long-animation-frame') >= 0;"
	"new PerformanceObserver(function (l) { l.getEntries().forEach(function (e) { r.loaf = (r.loaf || 0) + 1;"
	" if (e.duration >= 50) r.loafd = 'ge50'; if (e.scripts.length > 0) r.loafs = e.scripts[0].invokerType; }); done(); })"
	".observe({ type: 'long-animation-frame', buffered: true });"
	"var w = new Worker('/owl.js'); w.onmessage = function (e) { r.wgl = e.data; done(); };"
	"requestAnimationFrame(function () { busy(); });"
	"setTimeout(busy, 1000);"
	"done();"
	"</script></body></html>";

LOCAL CONST char script_owl[] =
	"var c = new OffscreenCanvas(4, 4), g = c.getContext('webgl');"
	"if (!g) { postMessage('none'); } else { g.clearColor(1, 0, 0, 1); g.clear(g.COLOR_BUFFER_BIT);"
	" var p = new Uint8Array(4); g.readPixels(0, 0, 1, 1, g.RGBA, g.UNSIGNED_BYTE, p);"
	" postMessage(g.getParameter(g.VERSION).slice(0, 9).replace(' ', '_') + ':' + Array.prototype.join.call(p, ',')); }";

/*
 * The pages of test_blink_glw: two dedicated workers draw with WebGL (1
 * and 2) on OffscreenCanvases of their own while the page makes WebGL
 * contexts of its own, for 4 s, all compiling shaders with numbers in
 * them all the time; each reads one pixel back. The page's web font
 * (@font-face) is asked for first from the HTTP cache alone, then from
 * the server.
 */
#define GLW_COMPILE \
	"function compile(g) { var s = g.createShader(g.FRAGMENT_SHADER), v = g.createShader(g.VERTEX_SHADER), q = g.createProgram();" \
	" g.shaderSource(s, 'precision mediump float; void main() { gl_FragColor = vec4(0.125, ' + Math.random() + ', 0.375, 1.0); }');" \
	" g.shaderSource(v, 'attribute vec4 a; void main() { gl_Position = a * ' + Math.random() + '; }');" \
	" g.compileShader(s); g.compileShader(v); g.attachShader(q, s); g.attachShader(q, v); g.linkProgram(q);" \
	" var ok = g.getProgramParameter(q, g.LINK_STATUS); g.deleteProgram(q); g.deleteShader(s); g.deleteShader(v); return ok; }"

LOCAL CONST char page_glw[] =
	"<!DOCTYPE html><html><head><title>glw</title>"
	"<style>@font-face { font-family: T; src: url(/glw.woff2) format('woff2'); }</style></head>"
	"<body><p style='font-family: T'>font</p><script>var r = {}, n = 0, bad = 0, t0 = performance.now();"
	"try { document.querySelector('!glw'); } catch (e) { r.qs = e.name; }"
	"function done() { document.title = 'glw ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	GLW_COMPILE
	"document.fonts.load('16px T').then(function () { r.font = 'done'; done(); }, function () { r.font = 'done'; done(); });"
	"for (var i = 0; i < 2; i++) { var w = new Worker('/glw.js'); w.onmessage = function (e) { r['w' + e.data.k] = e.data.v; done(); };"
	" w.postMessage(i); }"
	"function main() { var c = document.createElement('canvas'); c.width = c.height = 8; var g = c.getContext('webgl'), p = new Uint8Array(4);"
	" if (!compile(g)) bad++; g.clearColor(0, 1, 0, 1); g.clear(g.COLOR_BUFFER_BIT);"
	" g.readPixels(0, 0, 1, 1, g.RGBA, g.UNSIGNED_BYTE, p); n++; r.main = Array.prototype.join.call(p, ',');"
	" if (n < 5 || performance.now() - t0 < 4000) { setTimeout(main, 50); return; }"
	" r.mainn = n >= 5 ? 'many' : n; r.bad = bad; done(); }"
	"main();"
	"</script></body></html>";

/*
 * After the drawing, each worker reads a pixel back asynchronously
 * (WebGL 2: readPixels into a pixel pack buffer, a fence polled with
 * clientWaitSync from a timer, then getBufferSubData and getError) and
 * waits for a link through
 * KHR_parallel_shader_compile (COMPLETION_STATUS_KHR polled), each for
 * 3 s at most, then gives getError(): "sig:<pixel>:<error>" or "nosig"
 * ("nofence" in WebGL 1), "done", "fail" or "nodone" ("noext" without
 * the extension)
 */
LOCAL CONST char script_glw[] =
	GLW_COMPILE
	"function fence(g, then) { if (!g.fenceSync) { then('nofence'); return; }"
	" var b = g.createBuffer(), q = new Uint8Array(4); g.bindBuffer(g.PIXEL_PACK_BUFFER, b); g.bufferData(g.PIXEL_PACK_BUFFER, 4, g.STREAM_READ);"
	" g.readPixels(0, 0, 1, 1, g.RGBA, g.UNSIGNED_BYTE, 0); g.bindBuffer(g.PIXEL_PACK_BUFFER, null);"
	" var f = g.fenceSync(g.SYNC_GPU_COMMANDS_COMPLETE, 0), t1 = performance.now(); g.flush();"
	" (function poll() { var s = g.clientWaitSync(f, 0, 0);"
	"  if (s == g.ALREADY_SIGNALED || s == g.CONDITION_SATISFIED) {"
	"   var st = g.getSyncParameter(f, g.SYNC_STATUS) == g.SIGNALED ? 'sig' : 'half'; g.deleteSync(f);"
	"   g.bindBuffer(g.PIXEL_PACK_BUFFER, b); g.getBufferSubData(g.PIXEL_PACK_BUFFER, 0, q); g.bindBuffer(g.PIXEL_PACK_BUFFER, null);"
	"   then(st + ':' + Array.prototype.join.call(q, ',') + ':' + g.getError()); return; }"
	"  if (performance.now() - t1 > 3000) { then('nosig'); return; } setTimeout(poll, 10); })(); }"
	"function par(g, then) { var x = g.getExtension('KHR_parallel_shader_compile'); if (!x) { then('noext'); return; }"
	" var s = g.createShader(g.FRAGMENT_SHADER), v = g.createShader(g.VERTEX_SHADER), q = g.createProgram(), t1 = performance.now();"
	" g.shaderSource(s, 'precision mediump float; void main() { gl_FragColor = vec4(0.5); }');"
	" g.shaderSource(v, 'attribute vec4 a; void main() { gl_Position = a; }');"
	" g.compileShader(s); g.compileShader(v); g.attachShader(q, s); g.attachShader(q, v); g.linkProgram(q);"
	" (function poll() { if (g.getProgramParameter(q, x.COMPLETION_STATUS_KHR)) {"
	"   then(g.getProgramParameter(q, g.LINK_STATUS) ? 'done' : 'fail'); return; }"
	"  if (performance.now() - t1 > 3000) { then('nodone'); return; } setTimeout(poll, 10); })(); }"
	"onmessage = function (e) { var k = e.data, c = new OffscreenCanvas(8, 8), g = c.getContext(k ? 'webgl2' : 'webgl'),"
	" t0 = performance.now(), n = 0, bad = 0, p = new Uint8Array(4);"
	" if (!g) { postMessage({ k: k, v: 'none' }); return; }"
	" (function run() { for (var i = 0; i < 5; i++) { if (!compile(g)) bad++; g.clearColor(1, 0, 0, 1); g.clear(g.COLOR_BUFFER_BIT);"
	"  g.readPixels(0, 0, 1, 1, g.RGBA, g.UNSIGNED_BYTE, p); n++; }"
	"  if (performance.now() - t0 < 4000) { setTimeout(run, 10); return; }"
	"  fence(g, function (fs) { par(g, function (ps) {"
	"   postMessage({ k: k, v: Array.prototype.join.call(p, ',') + ':' + ( n > 20 ? 'many' : n ) + ':' + bad + ':' + fs + ':' + ps + ':' + g.getError() }); }); }); })(); };";

/*
 * The pages of test_blink_csp. "/csa" is under a CSP whose scripts must
 * carry the nonce "aaa"; its script goes on to "/csb", which is under
 * one of its own (nonce "bbb") and no longer under the first: its inline
 * script and its external one (/csb.js), both with the nonce "bbb", run,
 * and the nonce is hidden from the attribute but not from the property.
 * Its fetch() to another origin ("localhost") that does not follow
 * redirects ends at the redirect, whose CORS headers allow the page: it
 * is an opaque redirect, and where it leads (/cst) is not asked for. A
 * fetch() and an XMLHttpRequest POST to its own origin are not CORS
 * requests: they carry "Sec-Fetch-Site: same-origin" (the server says
 * which it was given), and their answers have no CORS headers.
 */
LOCAL CONST char page_csa[] =
	"<!DOCTYPE html><html><head><title>csa</title></head><body>"
	"<script nonce='aaa'>location.href = '/csb';</script></body></html>";

LOCAL CONST char page_csb[] =
	"<!DOCTYPE html><html><head><title>csb</title><script nonce='bbb'>var r = { inl: 'ok' };"
	"function done() { document.title = 'csb ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"</script><script nonce='bbb' src='/csb.js'></script></head><body><script nonce='bbb'>"
	"fetch('http://localhost:18172/csr', { redirect: 'manual', credentials: 'include' })"
	".then(function (x) { r.man = x.type; done(); }, function (e) { r.man = 'err'; done(); });"
	"fetch('/csf', { method: 'POST', body: 'a=1', headers: { 'X-Same-Domain': '1',"
	" 'Content-Type': 'application/x-www-form-urlencoded;charset=UTF-8' } })"
	".then(function (x) { return x.text(); }).then(function (t) { r.same = t; done(); }, function () { r.same = 'err'; done(); });"
	"var x = new XMLHttpRequest(); x.open('POST', '/csx'); x.setRequestHeader('X-Same-Domain', '1');"
	"x.onload = function () { r.xhr = x.status + ':' + x.responseText; done(); };"
	"x.onerror = function () { r.xhr = 'err'; done(); }; x.send('b=2');"
	"done();</script></body></html>";

/*
 * The second page of test_blink_csp: "http://localhost:18172/csc" is
 * redirected to another site (127.0.0.1), whose redirect sets a cookie
 * without a SameSite attribute (Lax by default) before it goes on to
 * "/cse". A window's navigation follows its redirects as its own site,
 * so the cookie is kept, and the page's own request to "/csq" sends it
 * ("cookie=yes"). csk_tag is the cookie's value for this run.
 */
LOCAL UW	csk_tag;

LOCAL CONST char page_cse[] =
	"<!DOCTYPE html><html><head><title>cse</title></head><body><script>"
	"fetch('/csq').then(function (x) { return x.text(); }).then(function (t) { document.title = 'cse ' + t; },"
	" function () { document.title = 'cse err'; });</script></body></html>";

LOCAL CONST char script_csb[] =
	"r.ext = 'ok'; r.nonce = document.currentScript.nonce;"
	"r.attr = document.currentScript.getAttribute('nonce') === '' ? 'hidden' : 'shown'; done();";

/*
 * The page of test_blink_hist, in turn: an iframe's documents and its
 * fragment (set after its load event: one set during it replaces the
 * entry) make entries of the session history (history.length), which
 * history.back() goes back through (the fragment, then the document,
 * fetched again as a back_forward navigation); the iframe reloaded is a
 * reload; another iframe's document came by a redirect (redirectCount);
 * a waited-for XMLHttpRequest has its status line's reason phrase; a
 * smooth scroll of a box moves over frames, not at once; a dedicated
 * worker's requestAnimationFrame is called with a time; and a fetch()
 * whose body the server sends in two parts 1.5 s apart is read part by
 * part as they come.
 */
LOCAL CONST char page_hist[] =
	"<!DOCTYPE html><html><head><title>hst</title></head><body>"
	"<div id='d' style='height:100px;overflow:auto'><div style='height:2000px'>x</div></div>"
	"<iframe id='f' src='/hst-a'></iframe><iframe id='g'></iframe><script>"
	"var r = {}, f = document.getElementById('f'), g = document.getElementById('g'),"
	" d = document.getElementById('d'), L0 = 0;"
	"function done() { document.title = 'hst ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"function nt(w) { var e = w.performance.getEntriesByType('navigation')[0]; return e ? e : {}; }"
	"function h1() { L0 = history.length; f.onload = h2; f.src = '/hst-b'; }"
	"function h2() { f.onload = null; r.len1 = history.length - L0; setTimeout(h2b, 50); }"
	"function h2b() { f.contentWindow.addEventListener('hashchange', h2c, { once: true });"
	" f.contentWindow.location.hash = 'x'; r.len2 = history.length - L0; done(); }"
	"function h2c() { f.contentWindow.addEventListener('hashchange', h3, { once: true }); history.back(); }"
	"function h3() { r.back1 = f.contentWindow.location.hash === '' ? 'ok' : 'no'; done(); f.onload = h4; history.back(); }"
	"function h4() { console.log('hst h4'); f.onload = null; r.back2 = f.contentWindow.location.pathname; r.ntb = nt(f.contentWindow).type;"
	" f.onload = h5; f.contentWindow.location.reload(); }"
	"function h5() { f.onload = null; r.ntr = nt(f.contentWindow).type; g.onload = h6; g.src = '/hst-r'; }"
	"function h6() { g.onload = null; r.redir = nt(g.contentWindow).redirectCount; other(); done(); }"
	"function other() {"
	" var x = new XMLHttpRequest(); x.open('GET', '/hst-st', false); x.send();"
	" r.st = (x.status + ' ' + x.statusText).replace(/ /g, '_');"
	" d.scrollTo({ top: 300, behavior: 'smooth' }); r.sm0 = d.scrollTop;"
	" setTimeout(function () { r.sm1 = d.scrollTop; done(); }, 2500);"
	" var w = new Worker('/hst.js'); w.onmessage = function (e) { r.wraf = e.data; done(); };"
	" fetch('/hst-slow').then(function (res) { var rd = res.body.getReader(), first = 0;"
	"  function pump() { return rd.read().then(function (c) {"
	"   if (c.done) { r.prog = performance.now() - first > 1000 ? 'yes' : 'no'; done(); return; }"
	"   if (!first) first = performance.now(); return pump(); }); }"
	"  return pump(); }); }"
	"window.onload = function () { setTimeout(h1, 100); };"
	"</script></body></html>";

LOCAL CONST char script_hist[] =
	"requestAnimationFrame(function (t) { postMessage(typeof t + ':' + (t > 0)); });";

/*
 * The page of test_blink_api2: in turn, a WebSocketStream's echo
 * through the server's "/ws", a PaymentRequest (no method can be paid
 * with: canMakePayment() and show()), a passkey made and signed in with
 * (the signature checked with crypto.subtle against the key it gave),
 * and FedCM with the server as the identity provider ("/fed.json").
 * The title lists what each gave.
 */
LOCAL CONST char page_api2[] =
	"<!DOCTYPE html><html><head><title>api2</title></head><body><script>var r = [];"
	"function done() { document.title = 'api2 ' + r.join(' '); }"
	"function der2raw(d) { d = new Uint8Array(d); var i = 2, out = new Uint8Array(64);"
	" for (var k = 0; k < 2; k++) { i++; var l = d[i++], v = d.slice(i, i + l); i += l;"
	"  while (v.length > 32 && v[0] == 0) v = v.slice(1); out.set(v, k * 32 + 32 - v.length); }"
	" return out; }"
	"function cat(a, b) { var o = new Uint8Array(a.byteLength + b.byteLength);"
	" o.set(new Uint8Array(a), 0); o.set(new Uint8Array(b), a.byteLength); return o; }"
	"async function run() {"
	" try { var ws = new WebSocketStream('ws://127.0.0.1:18126/ws'); var o = await ws.opened;"
	"  var w = o.writable.getWriter(), rd = o.readable.getReader(); await w.write('hi');"
	"  var m = await rd.read(); r.push('wss=' + m.value); ws.close(); await ws.closed; }"
	" catch (e) { r.push('wss=err:' + e.name); }"
	" try { var pr = new PaymentRequest([{ supportedMethods: 'https://pay.example/x' }],"
	"   { total: { label: 't', amount: { currency: 'JPY', value: '1' } } });"
	"  var can = await pr.canMakePayment(); var why = 'none';"
	"  try { await pr.show(); } catch (e) { why = e.name; } r.push('pay=' + can + ',' + why); }"
	" catch (e) { r.push('pay=err:' + e.name); }"
	" try { var c = await navigator.credentials.create({ publicKey: { rp: { name: 't' },"
	"   user: { id: new Uint8Array([1, 2]), name: 'alice', displayName: 'Alice' },"
	"   challenge: new Uint8Array(16), pubKeyCredParams: [{ type: 'public-key', alg: -7 }] } });"
	"  var g = await navigator.credentials.get({ publicKey: { challenge: new Uint8Array([5, 6, 7]),"
	"   allowCredentials: [{ type: 'public-key', id: c.rawId }] } });"
	"  var key = await crypto.subtle.importKey('spki', c.response.getPublicKey(),"
	"   { name: 'ECDSA', namedCurve: 'P-256' }, false, ['verify']);"
	"  var h = await crypto.subtle.digest('SHA-256', g.response.clientDataJSON);"
	"  var ok = await crypto.subtle.verify({ name: 'ECDSA', hash: 'SHA-256' }, key,"
	"   der2raw(g.response.signature), cat(g.response.authenticatorData, h));"
	"  r.push('pk=' + c.type + ',' + c.response.getPublicKeyAlgorithm() + ',' + ok); }"
	" catch (e) { r.push('pk=err:' + e.name + ':' + e.message); }"
	" try { var t = await navigator.credentials.get({ identity: { providers: [{"
	"   configURL: 'http://127.0.0.1:18126/fed.json', clientId: 'c1', nonce: 'n1' }] } });"
	"  r.push('fed=' + t.token); }"
	" catch (e) { r.push('fed=err:' + e.name); }"
	" done(); }"
	"run();"
	"</script></body></html>";

/*
 * The page of test_blink_zone: its title says, every 300 ms, the time
 * zone the page started in and the one it is in now, each with the
 * offset of 1 July 2026 12:00 UTC (summer time where there is one), in
 * minutes east
 */
LOCAL CONST char page_zone[] =
	"<!DOCTYPE html><html><head><title>tz</title></head><body><script>"
	"function z() { return Intl.DateTimeFormat().resolvedOptions().timeZone + ' ' +"
	" (-new Date(Date.UTC(2026, 6, 1, 12)).getTimezoneOffset()); }"
	"var first = z();"
	"setInterval(function () { document.title = 'tz ' + first + ' ' + z(); }, 300);"
	"</script></body></html>";

/*
 * The page of test_blink_coi, served with Cross-Origin-Opener-Policy
 * same-origin and Cross-Origin-Embedder-Policy require-corp: it is cross-
 * origin isolated, has SharedArrayBuffer and shared WebAssembly memory,
 * shares a SharedArrayBuffer with a dedicated worker that is isolated as
 * well; of two images of another origin, the one whose response says
 * Cross-Origin-Resource-Policy cross-origin loads and the one that says
 * nothing does not; of two iframes of its origin, the one whose document
 * has COEP require-corp comes in and the one without is blocked (the
 * frame shows the error document, whose origin the page cannot look
 * into). Then IndexedDB as a page with several parts opens a database:
 * a second open asked while the first one's upgrade runs is given the
 * store the upgrade made; an upgrade to version 2 tells the two open
 * connections, which close, and then runs; a deletion waits for the
 * connection it tells to close.
 */
LOCAL CONST char page_coi[] =
	"<!DOCTYPE html><html><head><title>coi</title></head><body><script>var r = [];"
	"function done() { document.title = 'coi ' + r.join(' '); }"
	"function idbReq(q) { return new Promise(function (ok, no) { q.onsuccess = function () { ok(q.result); }; q.onerror = function () { no(q.error); }; }); }"
	"function img(u) { return new Promise(function (ok) { var i = new Image(); i.onload = function () { ok('load'); };"
	" i.onerror = function () { ok('error'); }; i.src = u; }); }"
	"async function run() { try {"
	" r.push('coi=' + self.crossOriginIsolated); r.push('sab=' + typeof SharedArrayBuffer);"
	" try { var m = new WebAssembly.Memory({ initial: 1, maximum: 2, shared: true });"
	"  r.push('wasmshared=' + (m.buffer instanceof SharedArrayBuffer)); } catch (e) { r.push('wasmshared=' + e.name); }"
	" var src = 'onmessage = function (e) { var a = new Int32Array(e.data); Atomics.store(a, 0, 42);'"
	"  + ' postMessage(String(self.crossOriginIsolated)); };';"
	" var w = new Worker(URL.createObjectURL(new Blob([src], { type: 'text/javascript' })));"
	" var sab = new SharedArrayBuffer(16);"
	" var wc = await new Promise(function (ok) { w.onmessage = function (e) { ok(e.data); }; w.onerror = function () { ok('error'); };"
	"  w.postMessage(sab); setTimeout(function () { ok('none'); }, 8000); });"
	" r.push('worker=' + wc + ',' + new Int32Array(sab)[0]);"
	" r.push('corpyes=' + await img('http://localhost:18181/coi-yes'));"
	" r.push('corpno=' + await img('http://localhost:18181/coi-no'));"
	" function frame(u) { return new Promise(function (ok) { var f = document.createElement('iframe'); f.onload = function () {"
	"  var d = null; try { d = f.contentDocument; } catch (e) {} ok(d ? d.title : 'null'); }; f.src = u; document.body.appendChild(f); }); }"
	" r.push('frameyes=' + await frame('/coi-fy') + ' frameno=' + await frame('/coi-fn'));"
	" } catch (e) { r.push('err=' + e.name + ':' + e.message); }"
	" try { var vc = 0;"
	"  var q1 = indexedDB.open('zq', 1); q1.onupgradeneeded = function () { q1.result.createObjectStore('s'); };"
	"  var q2 = indexedDB.open('zq', 1);"
	"  var db1 = await idbReq(q1), db2 = await idbReq(q2);"
	"  try { db2.transaction('s'); r.push('idbq=ok'); } catch (e) { r.push('idbq=' + e.name); }"
	"  db1.onversionchange = function () { vc++; db1.close(); }; db2.onversionchange = function () { vc++; db2.close(); };"
	"  var q3 = indexedDB.open('zq', 2); q3.onupgradeneeded = function () { q3.result.createObjectStore('t'); };"
	"  var db3 = await idbReq(q3); r.push('idbv=' + vc + ',' + Array.from(db3.objectStoreNames).join('/'));"
	"  db3.onversionchange = function () { db3.close(); };"
	"  await new Promise(function (ok, no) { var d = indexedDB.deleteDatabase('zq'); d.onsuccess = ok; d.onerror = no; });"
	"  r.push('idbdel=ok');"
	" } catch (e) { r.push('idberr=' + e.name + ':' + e.message); } r.push('end'); done(); }"
	"run();"
	"</script></body></html>";

LOCAL CONST char svg_dot[] =
	"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2\" height=\"2\"><rect width=\"2\" height=\"2\" fill=\"red\"/></svg>";

/*
 * The page of test_blink_api3: WebXR (no immersive session, an inline
 * one), the delegated ink trail, the remote playback of a video (no
 * device), FedCM's login status, the screens (getScreenDetails, its
 * permission asked on a panel), the local fonts (queryLocalFonts, its
 * permission asked too), and a CSS paint worklet's module. Before the
 * click, a storage bucket's database and cache, apart from the default
 * bucket's, and the bucket deleted; a file of the old FileSystem API
 * written, listed and read back.
 */
LOCAL CONST char page_api3[] =
	"<!DOCTYPE html><html><head><title>api3</title></head><body><video id=\"v\"></video>"
	"<div id=\"pw\" style=\"width:40px;height:40px\"></div><script>var r = [];"
	"function done() { document.title = 'api3 ' + r.join(' '); }"
	"function wait(ms) { return new Promise(function (ok) { setTimeout(ok, ms); }); }"
	"function idbReq(q) { return new Promise(function (ok, no) { q.onsuccess = function () { ok(q.result); }; q.onerror = function () { no(q.error); }; }); }"
	"async function buckets() { try {"
	" var b = await navigator.storageBuckets.open('b1');"
	" var oq = b.indexedDB.open('d', 1); oq.onupgradeneeded = function () { oq.result.createObjectStore('s'); };"
	" var db = await idbReq(oq); var tx = db.transaction('s', 'readwrite'); tx.objectStore('s').put('in-b1', 'k');"
	" await new Promise(function (ok) { tx.oncomplete = ok; });"
	" var v = await idbReq(db.transaction('s').objectStore('s').get('k')); db.close();"
	" var dq = indexedDB.open('d', 1); dq.onupgradeneeded = function () { dq.result.createObjectStore('s'); };"
	" var d0 = await idbReq(dq); var v0 = await idbReq(d0.transaction('s').objectStore('s').get('k')); d0.close();"
	" var c = await b.caches.open('c'); await c.put('/x', new Response('cached'));"
	" var inDefault = await caches.has('c');"
	" r.push('bk=' + v + ',' + (v0 === undefined ? 'apart' : 'shared') + ','"
	"  + (await (await c.match('/x')).text()) + ',' + (inDefault ? 'shared' : 'apart') + ',' + (await navigator.storageBuckets.keys()).join('/'));"
	" await navigator.storageBuckets.delete('b1'); r.push('bkdel=' + (await navigator.storageBuckets.keys()).length);"
	" } catch (e) { r.push('bk=' + e.name + ':' + e.message); } done(); }"
	"buckets();"
	"function fsReq(f) { return new Promise(function (ok, no) { f(ok, no); }); }"
	"async function oldfs() { try {"
	" var fs = await fsReq(function (ok, no) { webkitRequestFileSystem(TEMPORARY, 1024, ok, no); });"
	" var dir = await fsReq(function (ok, no) { fs.root.getDirectory('d', { create: true }, ok, no); });"
	" var fe = await fsReq(function (ok, no) { dir.getFile('a.txt', { create: true }, ok, no); });"
	" var w = await fsReq(function (ok, no) { fe.createWriter(ok, no); });"
	" await new Promise(function (ok, no) { w.onwriteend = ok; w.onerror = no; w.write(new Blob(['fs-data'])); });"
	" var file = await fsReq(function (ok, no) { fe.file(ok, no); });"
	" var names = await fsReq(function (ok, no) { dir.createReader().readEntries(ok, no); });"
	" var back = await fsReq(function (ok, no) { webkitResolveLocalFileSystemURL(fe.toURL(), ok, no); });"
	" r.push('fs=' + (await file.text()) + ',' + names.map(function (x) { return x.name; }).join('/') + ',' + back.fullPath);"
	" } catch (e) { r.push('fs=' + e.name + ':' + e.message); } done(); }"
	"oldfs();"
	"async function run() {"
	" try { r.push('vr=' + await navigator.xr.isSessionSupported('immersive-vr')); } catch (e) { r.push('vr=' + e.name); }"
	" try { var xs = await navigator.xr.requestSession('inline'); r.push('inline=' + xs.visibilityState); await xs.end(); }"
	" catch (e) { r.push('inline=' + e.name); }"
	" try { var p = await navigator.ink.requestPresenter(); r.push('ink=' + (p ? 'ok' : 'none')); } catch (e) { r.push('ink=' + e.name); }"
	" try { var v = document.getElementById('v'); r.push('remote=' + v.remote.state);"
	"  await v.remote.watchAvailability(function () {}); r.push('avail=watched'); } catch (e) { r.push('avail=' + e.name); }"
	" try { await navigator.login.setStatus('logged-in'); r.push('login=ok'); } catch (e) { r.push('login=' + e.name); }"
	" try { await CSS.paintWorklet.addModule(URL.createObjectURL(new Blob(['registerPaint(\\'dot\\', class {"
	"  paint(c, s) { c.fillStyle = \\'green\\'; c.fillRect(0, 0, s.width, s.height); } });'], { type: 'text/javascript' })));"
	"  document.getElementById('pw').style.backgroundImage = 'paint(dot)'; r.push('pw=ok'); } catch (e) { r.push('pw=' + e.name); }"
	" done();"
	" try { var sd = await window.getScreenDetails(); r.push('screens=' + sd.screens.length); } catch (e) { r.push('screens=' + e.name); }"
	" done();"
	" try { var f = await window.queryLocalFonts(); r.push('fonts=' + (f.length > 0 ? 'some' : 'none')); } catch (e) { r.push('fonts=' + e.name); }"
	" done(); }"
	"document.body.onclick = run;"
	"</script></body></html>";

/*
 * The page of test_blink_api4: the plugins' lists and the PDF viewer's
 * flag, whether the top level document has its storage, a media
 * element's audio output (sinkId, setSinkId), the device orientation's
 * events, a PressureObserver of the processors, a MediaStreamTrackProcessor
 * reading a canvas's stream, and an EyeDropper opened by a press of its
 * button, whose colour is that of the red box pressed next. It writes a
 * file of the origin private file system and reads it back, lists and
 * resolves, removes an entry, and has its worker ("/opfsw.js") work a
 * file through a sync access handle. "/api4b", in the browser's next
 * run, finds both files kept and removes them. Its other worker
 * ("/msew.js") makes a MediaSource, hands the page its handle for a video's
 * srcObject, and appends the VP9 video to it.
 */
LOCAL CONST char page_api4[] =
	"<!DOCTYPE html><html><head><title>api4</title></head><body style=\"margin:0\">"
	"<button id=\"b1\" style=\"position:absolute;left:20px;top:20px;width:160px;height:40px\">pick</button>"
	"<div style=\"position:absolute;left:20px;top:100px;width:80px;height:60px;background:rgb(200,0,0)\"></div>"
	"<video id=\"v\" muted style=\"position:absolute;left:300px;top:20px\"></video>"
	"<canvas id=\"c\" width=\"16\" height=\"8\" style=\"position:absolute;left:300px;top:200px\"></canvas>"
	"<video id=\"wv\" muted autoplay style=\"position:absolute;left:300px;top:250px\"></video>"
	"<script>var r = {};"
	"var mw = new Worker('/msew.js');"
	"mw.onmessage = function (e) {"
	" if ( e.data && e.data.handle ) { var wv = document.getElementById('wv'); wv.srcObject = e.data.handle;"
	"  wv.addEventListener('loadeddata', function () { r.wmse = 'played:' + wv.videoWidth + 'x' + wv.videoHeight; done(); });"
	"  return; }"
	" var i = e.data.indexOf(':'); r[e.data.slice(0, i)] = e.data.slice(i + 1); done(); };"
	"function done() { document.title = 'api4 ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"r.plugins = ( navigator.plugins instanceof PluginArray ) + ':' + ( navigator.mimeTypes instanceof MimeTypeArray )"
	" + ':' + typeof navigator.pdfViewerEnabled;"
	"r.dor = ( 'DeviceOrientationEvent' in window ) + ':' + ( 'DeviceMotionEvent' in window );"
	"navigator.mediaCapabilities.encodingInfo({ type: 'webrtc', video: { contentType: 'video/VP8',"
	" width: 64, height: 48, bitrate: 100000, framerate: 10 } })"
	" .then(function (x) { r.enc = x.supported + ':' + x.smooth; done(); }, function (e) { r.enc = e.name; done(); });"
	"crypto.subtle.generateKey({ name: 'HMAC', hash: 'SHA-256' }, true, ['sign'])"
	" .then(function (k) { var c = structuredClone(k); r.clone = c.algorithm.name + ':' + c.extractable; done(); })"
	" .catch(function (e) { r.clone = e.name; done(); });"
	"document.hasStorageAccess().then(function (a) { r.sa = a; done(); }, function (e) { r.sa = e.name; done(); });"
	"var v = document.getElementById('v'); r.sink = JSON.stringify(v.sinkId);"
	"v.setSinkId('').then(function () { r.setsink = 'ok'; done(); }, function (e) { r.setsink = e.name; done(); });"
	"try { var po = new PressureObserver(function (recs) {"
	"  r.press = recs[0].source + ':' + recs[0].state; done(); po.disconnect(); });"
	" po.observe('cpu').catch(function (e) { r.press = e.name; done(); }); } catch (e) { r.press = 'x:' + e; done(); }"
	"var c = document.getElementById('c'), cx = c.getContext('2d');"
	"function paint() { cx.fillStyle = '#00f'; cx.fillRect(0, 0, 16, 8); } paint(); setInterval(paint, 100);"
	"try { var tr = c.captureStream(10).getVideoTracks()[0], mp = new MediaStreamTrackProcessor({ track: tr });"
	" mp.readable.getReader().read().then(function (x) {"
	"  r.mstp = x.value.codedWidth + 'x' + x.value.codedHeight; x.value.close(); done(); },"
	"  function (e) { r.mstp = e.name; done(); }); } catch (e) { r.mstp = 'x:' + e; done(); }"
	"document.getElementById('b1').onclick = function () {"
	" new EyeDropper().open().then(function (x) { r.eye = x.sRGBHex; done(); }, function (e) { r.eye = e.name; done(); }); };"
	"(async function () {"
	" try { var root = await navigator.storage.getDirectory();"
	"  var d = await root.getDirectoryHandle('dir', { create: true });"
	"  var f = await d.getFileHandle('a.txt', { create: true });"
	"  var w = await f.createWritable(); await w.write('opfs text'); await w.close();"
	"  var t = await (await f.getFile()).text(), names = [], names2 = [];"
	"  for await (var e of d.entries()) names.push(e[0] + ':' + e[1].kind);"
	"  var p = await root.resolve(f);"
	"  await d.getFileHandle('b.txt', { create: true }); await d.removeEntry('b.txt');"
	"  for await (var k of d.keys()) names2.push(k);"
	"  r.opfs = t + '|' + names.join(',') + '|' + p.join('/') + '|' + names2.join(',');"
	" } catch (e) { r.opfs = e.name + ':' + e.message; }"
	" done();"
	" var wk = new Worker('/opfsw.js');"
	" wk.onmessage = function (e) { var i = e.data.indexOf(':'); r[e.data.slice(0, i)] = e.data.slice(i + 1); done(); };"
	" wk.postMessage(1); })();"
	"done();"
	"</script></body></html>";

/*
 * The page of test_blink_face: what a page can see of the browser it runs
 * in, said on the console as one line ("FACE {...}") to set beside
 * Chrome's: window.chrome, the plugins, navigator's members, the user
 * agent and its client hints, the screen and the window, the clocks over
 * three seconds, the time zone, WebGL's renderer, the permissions, the
 * focus, the form of an error's stack, and the navigation's timing.
 */
LOCAL CONST char page_face[] =
	"<!DOCTYPE html><html><head><title>face</title></head><body><script>"
	"var o = {};"
	"function t(k, f) { try { o[k] = String(f()); } catch (e) { o[k] = 'ERR:' + e.name + ':' + e.message; } }"
	"function nat(f) { return Function.prototype.toString.call(f); }"
	"t('chrome', function () { return typeof window.chrome + ':' + (window.chrome ? Object.keys(chrome).join('+') : ''); });"
	"t('lt', function () { return nat(chrome.loadTimes) + '|' + JSON.stringify(Object.keys(chrome.loadTimes())) + '|' + chrome.loadTimes().connectionInfo; });"
	"t('csi', function () { var c = chrome.csi(); return Object.keys(c).join('+') + ':' + c.tran; });"
	"t('app', function () { return Object.keys(chrome.app).join('+') + ':' + nat(chrome.app.getDetails); });"
	"t('plugins', function () { return navigator.plugins.length + ':' + Array.prototype.map.call(navigator.plugins, function (p) { return p.name; }).join('+'); });"
	"t('mimes', function () { return navigator.mimeTypes.length + ':' + Array.prototype.map.call(navigator.mimeTypes, function (m) { return m.type + '/' + m.suffixes; }).join('+'); });"
	"t('pdf', function () { return navigator.pdfViewerEnabled; });"
	"t('wd', function () { return navigator.webdriver + ':' + ('webdriver' in navigator); });"
	"t('ua', function () { return navigator.userAgent; });"
	"t('appv', function () { return navigator.appVersion; });"
	"t('plat', function () { return navigator.platform; });"
	"t('vendor', function () { return navigator.vendor + ':' + navigator.product + ':' + navigator.productSub + ':' + navigator.vendorSub; });"
	"t('uad', function () { return JSON.stringify(navigator.userAgentData.toJSON()); });"
	"t('hc', function () { return navigator.hardwareConcurrency; });"
	"t('dm', function () { return navigator.deviceMemory; });"
	"t('langs', function () { return navigator.languages.join('+') + ':' + navigator.language; });"
	"t('mtp', function () { return navigator.maxTouchPoints; });"
	"t('cookie', function () { return navigator.cookieEnabled + ':' + navigator.doNotTrack + ':' + navigator.onLine; });"
	"t('scr', function () { return [screen.width, screen.height, screen.availWidth, screen.availHeight, screen.availLeft, screen.availTop, screen.colorDepth, screen.pixelDepth, screen.isExtended, screen.orientation.type].join(','); });"
	"t('win', function () { return [outerWidth, outerHeight, innerWidth, innerHeight, screenX, screenY, screenLeft, screenTop, devicePixelRatio].join(','); });"
	"t('conn', function () { var c = navigator.connection; return c ? [c.effectiveType, c.rtt, c.downlink, c.saveData, c.type].join(':') : 'none'; });"
	"t('perm', function () { return Notification.permission; });"
	"t('tz', function () { return Intl.DateTimeFormat().resolvedOptions().timeZone + ':' + new Date().getTimezoneOffset() + ':' + new Date(0).toString(); });"
	"t('loc', function () { return Intl.DateTimeFormat().resolvedOptions().locale + ':' + Intl.NumberFormat().resolvedOptions().locale; });"
	"t('focus', function () { return document.hasFocus() + ':' + document.visibilityState + ':' + document.hidden; });"
	"t('stack', function () { try { null.x; } catch (e) { return e.stack.split('\\n').slice(0, 2).join('|'); } });"
	"t('gl', function () { var g = document.createElement('canvas').getContext('webgl'); if ( !g ) return 'none';"
	" var x = g.getExtension('WEBGL_debug_renderer_info');"
	" return g.getParameter(g.VENDOR) + '|' + g.getParameter(g.RENDERER) + '|' + (x ? g.getParameter(x.UNMASKED_VENDOR_WEBGL) + '|' + g.getParameter(x.UNMASKED_RENDERER_WEBGL) : 'noext'); });"
	"t('gl2', function () { return !!document.createElement('canvas').getContext('webgl2'); });"
	"t('gpu', function () { return typeof navigator.gpu; });"
	"t('nhp', function () { var n = performance.getEntriesByType('navigation')[0]; return n.nextHopProtocol + ':' + n.type + ':' + n.responseStatus + ':' + n.transferSize; });"
	"t('mq', function () { return ['(pointer: fine)', '(hover: hover)', '(any-pointer: coarse)', '(prefers-color-scheme: dark)', '(prefers-reduced-motion: reduce)'].map(function (q) { return matchMedia(q).matches; }).join(','); });"
	"t('natives', function () { return [nat(navigator.permissions.query), nat(Function.prototype.toString), nat(document.createElement)].join('|'); });"
	"t('own', function () { return Object.getOwnPropertyNames(window).length + ':' + Object.getOwnPropertyNames(Navigator.prototype).length; });"
	"t('voices', function () { return typeof speechSynthesis + ':' + speechSynthesis.getVoices().length; });"
	"t('mdev', function () { return typeof navigator.mediaDevices + ':' + typeof navigator.mediaDevices.enumerateDevices; });"
	"t('bat', function () { return typeof navigator.getBattery; });"
	"t('codec', function () { var v = document.createElement('video'); return [v.canPlayType('video/mp4; codecs=\"avc1.42E01E\"'), v.canPlayType('video/webm; codecs=\"vp9\"'), v.canPlayType('video/mp4; codecs=\"av01.0.05M.08\"'), MediaSource.isTypeSupported('video/webm; codecs=\"vp09.00.10.08\"')].join(','); });"
	"t('tt', function () { return typeof trustedTypes + ':' + (window.trustedTypes ? trustedTypes.defaultPolicy : ''); });"
	"t('csp', function () { return typeof SecurityPolicyViolationEvent; });"
	"t('iso', function () { return crossOriginIsolated + ':' + isSecureContext + ':' + origin; });"
	"t('ai', function () { return ['LanguageDetector', 'Translator', 'Summarizer', 'Writer', 'Rewriter', 'Proofreader', 'LanguageModel',"
	" 'BarcodeDetector', 'FaceDetector', 'TextDetector', 'TCPSocket', 'UDPSocket', 'NDEFReader', 'ContactsManager', 'XRMediaBinding',"
	" 'WebPrintingManager', 'SmartCardResourceManager', 'SubApps', 'MLContext', 'SpellCheckCustomDictionary']"
	" .map(function (n) { return n + ':' + typeof window[n]; }).join(','); });"
	"var absent = ['share' in navigator, typeof CSS.animationWorklet, 'index' in ServiceWorkerRegistration.prototype,"
	" typeof TCPSocket, typeof maximize].join(':');"
	"var managed = typeof navigator.managed + ':' + typeof navigator.managed.getManagedConfiguration;"
	"function wid(f, s) { var e = document.createElement('span'); e.style.font = '20px ' + f; e.textContent = s;"
	" document.body.appendChild(e); var w = e.getBoundingClientRect().width; e.remove(); return w; }"
	"var fonts = [wid('serif', 'Hamburgefonstiv \\u660e\\u671d') === wid('\"Noto Serif JP\"', 'Hamburgefonstiv \\u660e\\u671d'),"
	" wid('serif', 'Hamburgefonstiv') !== wid('sans-serif', 'Hamburgefonstiv'),"
	" wid('monospace', 'iiiiiiiiii') === wid('monospace', 'MMMMMMMMMM'),"
	" wid('monospace', 'iiiiiiiiii') === wid('\"Noto Sans Mono CJK JP\"', 'iiiiiiiiii')].map(Number).join(':');"
	"var p0 = performance.now(), d0 = Date.now();"
	"Promise.all([navigator.permissions.query({name: 'notifications'}), navigator.permissions.query({name: 'geolocation'}),"
	" navigator.userAgentData.getHighEntropyValues(['architecture', 'bitness', 'model', 'platformVersion', 'uaFullVersion', 'fullVersionList', 'wow64', 'formFactors'])])"
	".then(function (a) { o.pq = a[0].state + ':' + a[1].state; o.hev = JSON.stringify(a[2]); }, function (e) { o.pq = 'ERR:' + e.name; })"
	".then(function () { setTimeout(function () {"
	" o.clock = Math.round(performance.now() - p0) + ':' + (Date.now() - d0);"
	" console.log('FACE ' + JSON.stringify(o)); document.title = 'face done absent=' + absent + ' managed=' + managed + ' fonts=' + fonts; }, 3000); });"
	"</script></body></html>";

/*
 * The page of test_blink_ai: the built-in AI. The LanguageDetector is
 * there and tells Japanese and English apart; the models a machine
 * downloads (the translation packs, Gemini Nano) are unavailable, as on
 * a machine that has none.
 */
LOCAL CONST char page_ai[] =
	"<!DOCTYPE html><html><head><title>ai</title></head><body><script>var r = {};"
	"function done() { document.title = 'ai ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"async function run() {"
	" try { r.ld = await LanguageDetector.availability(); var d = await LanguageDetector.create();"
	"  var a = await d.detect('\xe4\xbb\x8a\xe6\x97\xa5\xe3\x81\xaf\xe3\x81\xa8\xe3\x81\xa6\xe3\x82\x82\xe8\x89\xaf\xe3\x81\x84\xe5\xa4\xa9\xe6\xb0\x97\xe3\x81\xaa\xe3\x81\xae\xe3\x81\xa7\xe3\x80\x81\xe5\x85\xac\xe5\x9c\x92\xe3\x81\xb8\xe6\x95\xa3\xe6\xad\xa9\xe3\x81\xab\xe8\xa1\x8c\xe3\x81\x8d\xe3\x81\xbe\xe3\x81\x97\xe3\x81\x9f\xe3\x80\x82');"
	"  r.ja = a[0].detectedLanguage + ':' + (a[0].confidence > 0.5);"
	"  var b = await d.detect('The quick brown fox jumps over the lazy dog near the bank of the river.');"
	"  r.en = b[0].detectedLanguage + ':' + (b[0].confidence > 0.5); }"
	" catch (e) { r.ld = 'err:' + e.name; }"
	" done();"
	" try { r.tr = await Translator.availability({ sourceLanguage: 'en', targetLanguage: 'ja' }); } catch (e) { r.tr = 'err:' + e.name; }"
	" try { r.sum = await Summarizer.availability(); } catch (e) { r.sum = 'err:' + e.name; }"
	" try { r.lm = await LanguageModel.availability(); } catch (e) { r.lm = 'err:' + e.name; }"
	" try { await Summarizer.create(); r.sc = 'made'; } catch (e) { r.sc = e.name; }"
	" r.w = typeof Writer + ',' + typeof Rewriter + ',' + typeof Proofreader;"
	" done(); }"
	"run();"
	"</script></body></html>";

/*
 * The page of test_blink_iwa, on an origin the browser treats as an
 * isolated web app ("isolated=" line): Direct Sockets -- a TCPSocket to
 * the test's own server, a TCPServerSocket with a TCPSocket of the page
 * connected to it, a UDPSocket bound and another sending to it --,
 * window.maximize(), and Web Printing: its one printer, and a job of a
 * PDF sent to 印刷 that completes.
 */
LOCAL CONST char page_iwa[] =
	"<!DOCTYPE html><html><head><title>iwa</title></head><body style=\"margin:0\">"
	"<button id=\"b\" style=\"position:absolute;left:0;top:0;width:200px;height:40px\">max</button><script>var r = {};"
	"function done() { document.title = 'iwa ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"function text(b) { return new TextDecoder().decode(b); }"
	"async function run() {"
	" r.has = [crossOriginIsolated, typeof TCPSocket, typeof UDPSocket, typeof TCPServerSocket, typeof maximize].join(':'); done();"
	" try { var t = new TCPSocket('127.0.0.1', 18162); var o = await t.opened;"
	"  var w = o.writable.getWriter(); await w.write(new TextEncoder().encode('GET /iwa-echo HTTP/1.0\\r\\n\\r\\n'));"
	"  var rd = o.readable.getReader(), got = '';"
	"  for (;;) { var c = await rd.read(); if ( c.done ) break; got += text(c.value); }"
	"  r.tcp = got.indexOf('echo-ok') >= 0 ? 'ok' : JSON.stringify(got.slice(0, 40)); }"
	" catch (e) { r.tcp = 'err:' + e.name + ':' + e.message; }"
	" done();"
	" try { var s = new TCPServerSocket('127.0.0.1'); var so = await s.opened;"
	"  var c2 = new TCPSocket('127.0.0.1', so.localPort); var co = await c2.opened;"
	"  var conn = await so.readable.getReader().read(); var sc = await conn.value.opened;"
	"  await co.writable.getWriter().write(new TextEncoder().encode('ping'));"
	"  var x = await sc.readable.getReader().read(); r.srv = text(x.value); }"
	" catch (e) { r.srv = 'err:' + e.name + ':' + e.message; }"
	" done();"
	" try { var b = new UDPSocket({ localAddress: '127.0.0.1' }); var bo = await b.opened;"
	"  var u = new UDPSocket({ remoteAddress: '127.0.0.1', remotePort: bo.localPort }); var uo = await u.opened;"
	"  await uo.writable.getWriter().write({ data: new TextEncoder().encode('hi') });"
	"  var m = await bo.readable.getReader().read(); r.udp = text(m.value.data) + '@' + m.value.remoteAddress; }"
	" catch (e) { r.udp = 'err:' + e.name + ':' + e.message; }"
	" done();"
	" done(); }"
	"document.getElementById('b').onclick = async function () {"
	" try { await maximize(); r.max = 'ok'; } catch (e) { r.max = 'err:' + e.name; }"
	" done();"
	" try { var ps = await printing.getPrinters(); var a = await ps[0].fetchAttributes();"
	"  r.prn = ps.length + ':' + a.printerName + ':' + a.mediaColDefault.mediaSizeName;"
	"  var pdf = await (await fetch('/hello.pdf')).blob();"
	"  var job = await ps[0].submitPrintJob('iwa', pdf, { copies: 1 }); r.job = job.attributes().jobPages;"
	"  r.jst = await new Promise(function (ok) { job.onjobstatechange = function () {"
	"   var st = job.attributes().jobState; if ( st == 'completed' || st == 'aborted' || st == 'canceled' ) ok(st); }; }); }"
	" catch (e) { r.prn = 'err:' + e.name + ':' + e.message; }"
	" done(); };"
	"run();"
	"</script></body></html>";

/*
 * The page of test_blink_aa: a white triangle on black drawn with WebGL,
 * with antialias (the default) and without; the pixels of each read back
 * and those neither black nor white (the edge's blend) counted
 */
LOCAL CONST char page_aa[] =
	"<!DOCTYPE html><html><head><title>aa</title></head><body><script>var r = {};"
	"function draw(aa) { var c = document.createElement('canvas'); c.width = c.height = 64;"
	" var g = c.getContext('webgl', { antialias: aa }); if ( !g ) return 'none';"
	" var vs = g.createShader(g.VERTEX_SHADER); g.shaderSource(vs, 'attribute vec2 p; void main() { gl_Position = vec4(p, 0.0, 1.0); }'); g.compileShader(vs);"
	" var fs = g.createShader(g.FRAGMENT_SHADER); g.shaderSource(fs, 'precision mediump float; void main() { gl_FragColor = vec4(1.0); }'); g.compileShader(fs);"
	" var pr = g.createProgram(); g.attachShader(pr, vs); g.attachShader(pr, fs); g.linkProgram(pr); g.useProgram(pr);"
	" var b = g.createBuffer(); g.bindBuffer(g.ARRAY_BUFFER, b);"
	" g.bufferData(g.ARRAY_BUFFER, new Float32Array([-0.9, -0.8, 0.85, -0.3, -0.2, 0.9]), g.STATIC_DRAW);"
	" var l = g.getAttribLocation(pr, 'p'); g.enableVertexAttribArray(l); g.vertexAttribPointer(l, 2, g.FLOAT, false, 0, 0);"
	" g.clearColor(0, 0, 0, 1); g.clear(g.COLOR_BUFFER_BIT); g.drawArrays(g.TRIANGLES, 0, 3);"
	" var px = new Uint8Array(64 * 64 * 4); g.readPixels(0, 0, 64, 64, g.RGBA, g.UNSIGNED_BYTE, px);"
	" var mid = 0, white = 0; for (var i = 0; i < px.length; i += 4) { if ( px[i] == 255 ) white++; else if ( px[i] > 0 ) mid++; }"
	" return g.getContextAttributes().antialias + ',' + g.getParameter(g.SAMPLES) + ',' + (mid > 20 ? 'blended' : 'hard:' + mid) + ',' + (white > 500 ? 'filled' : 'empty'); }"
	"r.on = draw(true); r.off = draw(false);"
	"document.title = 'aa on=' + r.on + ' off=' + r.off;"
	"</script></body></html>";

/*
 * The page of test_blink_api5: a CSS paint worklet draws the box "pw"
 * green; an animation worklet's animator holds a WorkletAnimation of the
 * box "aw" at half its 1 s, so its opacity is 0.5. An iframe of another
 * site ("http://localhost:18148/sai") asks for its storage access handle
 * and works its first-party storage through it, and tells the page. An
 * accelerometer, on a machine without one, ends in its error; the
 * application's badge is set to 3.
 */
LOCAL CONST char page_api5[] =
	"<!DOCTYPE html><html><head><title>api5</title></head><body style=\"margin:0\">"
	"<div id=\"pw\" style=\"position:absolute;left:20px;top:20px;width:120px;height:80px\"></div>"
	"<div id=\"aw\" style=\"position:absolute;left:200px;top:20px;width:80px;height:80px;background:rgb(0,0,255)\"></div>"
	"<iframe src=\"http://localhost:18148/sai\" style=\"position:absolute;left:20px;top:200px;width:200px;height:60px;border:0\"></iframe>"
	"<script>var r = {};"
	"function done() { document.title = 'api5 ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"function frames(n) { return new Promise(function (ok) { (function f() { if ( n-- <= 0 ) ok(); else requestAnimationFrame(f); })(); }); }"
	"window.addEventListener('message', function (e) { r.sah = e.data; done(); });"
	"try { var s = new Accelerometer({ frequency: 10 });"
	" s.onerror = function (e) { r.sens = e.error.name; done(); };"
	" s.onreading = function () { r.sens = 'reading'; done(); }; s.start(); } catch (e) { r.sens = 'x:' + e.name; }"
	"r.sensors = typeof Accelerometer + ':' + typeof Gyroscope + ':' + typeof AbsoluteOrientationSensor;"
	"navigator.setAppBadge(3).then(function () { r.badge = 'set'; done(); }, function (e) { r.badge = e.name; done(); });"
	"(async function () {"
	" try { await CSS.paintWorklet.addModule('/pw.js');"
	"  document.getElementById('pw').style.backgroundImage = 'paint(box)'; r.pw = 'ok'; } catch (e) { r.pw = e.name; }"
	" done();"
	" try { r.aws = typeof CSS.animationWorklet + ':' + typeof WorkletAnimation;"
	"  await CSS.animationWorklet.addModule('/aw.js');"
	"  var el = document.getElementById('aw');"
	"  var eff = new KeyframeEffect(el, [{ opacity: 0 }, { opacity: 1 }], { duration: 1000 });"
	"  var a = new WorkletAnimation('half', eff); a.play();"
	"  await frames(20);"
	"  r.aw = getComputedStyle(el).opacity + ':' + a.playState;"
	" } catch (e) { r.aw = e.name + ':' + e.message; }"
	" done(); })();"
	"done();"
	"</script></body></html>";

LOCAL CONST char page_pw[] =
	"registerPaint('box', class { paint(c, s) { c.fillStyle = 'rgb(0,160,0)'; c.fillRect(0, 0, s.width, s.height); } });";

LOCAL CONST char page_aw[] =
	"registerAnimator('half', class { animate(t, effect) { effect.localTime = 500; } });";

LOCAL CONST char page_sai[] =
	"<!DOCTYPE html><html><body>sai<script>"
	"(async function () {"
	" var x = [];"
	"  function step(v) { x.push(v); parent.postMessage('at:' + x.join(','), '*'); }"
	" try { var h = await document.requestStorageAccess({ all: true });"
	"  h.localStorage.setItem('sa', 'v1'); step(localStorage.getItem('sa'));"
	"  h.sessionStorage.setItem('ss', 'v2'); step(h.sessionStorage.getItem('ss'));"
	"  var db = await new Promise(function (ok, no) { var q = h.indexedDB.open('sadb', 1);"
	"   q.onupgradeneeded = function () { q.result.createObjectStore('s'); };"
	"   q.onsuccess = function () { ok(q.result); }; q.onerror = function () { no(q.error); }; });"
	"  step(db.objectStoreNames.length); db.close();"
	"  step(await h.locks.request('sal', function () { return 'held'; }));"
	"  var c = await h.caches.open('sac'); await c.put('/x', new Response('cached'));"
	"  step(await (await c.match('/x')).text());"
	"  step((await h.getDirectory()).kind);"
	"  step((await h.estimate()).quota > 0);"
	"  var u = h.createObjectURL(new Blob(['blobsa'])); step(await (await fetch(u)).text()); h.revokeObjectURL(u);"
	"  var b1 = h.BroadcastChannel('sab'); step(b1.name + ':' + (b1 instanceof BroadcastChannel)); b1.close();"
	"  parent.postMessage(x.join(','), '*');"
	" } catch (e) { parent.postMessage(e.name + ':' + e.message, '*'); } })();"
	"</script></body></html>";

LOCAL CONST char page_opfsw[] =
	"onmessage = async function () {"
	" try { var root = await navigator.storage.getDirectory();"
	"  var fh = await root.getFileHandle('sync.bin', { create: true });"
	"  var ah = await fh.createSyncAccessHandle();"
	"  ah.write(new TextEncoder().encode('hello sync'), { at: 0 }); ah.flush();"
	"  var size = ah.getSize(), buf = new Uint8Array(size); ah.read(buf, { at: 0 });"
	"  ah.truncate(5); var size2 = ah.getSize(); ah.close();"
	"  postMessage('sah:' + new TextDecoder().decode(buf) + ':' + size + ':' + size2);"
	" } catch (e) { postMessage('sah:' + e.name + ':' + e.message); } };";

LOCAL CONST char page_msew[] =
	"if ( !MediaSource.canConstructInDedicatedWorker ) { postMessage('wmse:none'); } else {"
	" var ms = new MediaSource(), h = ms.handle; postMessage({ handle: h }, [h]);"
	" ms.addEventListener('sourceopen', function () {"
	"  var sb = ms.addSourceBuffer('video/webm; codecs=\"vp9\"');"
	"  fetch('/g.webm').then(function (x) { return x.arrayBuffer(); }).then(function (b) {"
	"   sb.addEventListener('updateend', function () {"
	"    if ( ms.readyState === 'open' ) ms.endOfStream(); postMessage('wsb:' + sb.buffered.length); });"
	"   sb.appendBuffer(b); }); }); }";

LOCAL CONST char page_api4b[] =
	"<!DOCTYPE html><html><head><title>api4b</title></head><body><script>var r = {};"
	"function done() { document.title = 'api4b ' + Object.keys(r).sort().map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"(async function () {"
	" try { var root = await navigator.storage.getDirectory(), d = await root.getDirectoryHandle('dir');"
	"  var t = await (await (await d.getFileHandle('a.txt')).getFile()).text();"
	"  var u = await (await (await root.getFileHandle('sync.bin')).getFile()).text();"
	"  r.kept = t + '|' + u; done();"
	"  await root.removeEntry('dir', { recursive: true }); await root.removeEntry('sync.bin');"
	"  var left = []; for await (var k of root.keys()) left.push(k); r.left = left.length;"
	" } catch (e) { r.err = e.name + ':' + e.message; }"
	" done(); })();"
	"</script></body></html>";

/*
 * The page of test_blink_api: what the page asks of the browser's services
 * and of Chromium's own parts -- crypto.subtle (HMAC signed and checked,
 * AES-GCM there and back), CompressionStream and DecompressionStream
 * (gzip there and back), BroadcastChannel (two of the same name),
 * navigator.locks, navigator.permissions, Notification.permission,
 * navigator.storage.estimate(), navigator.sendBeacon ("/beacon"),
 * createImageBitmap and an OffscreenCanvas's 2D context. The
 * title lists what each gave.
 */
LOCAL CONST char page_api[] =
	"<!DOCTYPE html><html><head><title>api</title></head><body><script>"
	"var r = {}, te = new TextEncoder(), td = new TextDecoder();"
	"function done() { document.title = 'api ' + ['hmac', 'aes', 'gz', 'bc', 'lock', 'perm', 'notif', 'quota', 'beacon', 'ibm', 'osc']"
	" .map(function (k) { return k + '=' + r[k]; }).join(' '); }"
	"function step(p) { return p.catch(function (e) { return 'err:' + (e && e.name); }); }"
	"var s = crypto.subtle;"
	"var a = step(s.importKey('raw', te.encode('key'), { name: 'HMAC', hash: 'SHA-256' }, false, ['sign', 'verify'])"
	" .then(function (k) { return s.sign('HMAC', k, te.encode('msg')).then(function (sig) {"
	"  return s.verify('HMAC', k, sig, te.encode('msg')); }); })).then(function (v) { r.hmac = v; });"
	"var iv = new Uint8Array(12);"
	"var b = step(s.generateKey({ name: 'AES-GCM', length: 128 }, false, ['encrypt', 'decrypt'])"
	" .then(function (k) { return s.encrypt({ name: 'AES-GCM', iv: iv }, k, te.encode('hello')).then(function (c) {"
	"  return s.decrypt({ name: 'AES-GCM', iv: iv }, k, c); }); }).then(function (p) { return td.decode(p); }))"
	" .then(function (v) { r.aes = v; });"
	"var c = step(new Response(new Blob(['zipzipzip']).stream().pipeThrough(new CompressionStream('gzip'))"
	" .pipeThrough(new DecompressionStream('gzip'))).text()).then(function (v) { r.gz = v; });"
	"var d = new Promise(function (res) { var c1 = new BroadcastChannel('k'), c2 = new BroadcastChannel('k');"
	" c2.onmessage = function (e) { res(e.data); }; c1.postMessage('bm');"
	" setTimeout(function () { res('none'); }, 4000); }).then(function (v) { r.bc = v; });"
	"var e = step(navigator.locks.request('L', function (l) { return l ? l.name + l.mode : 'nolock'; }))"
	" .then(function (v) { r.lock = v; });"
	"var f = step(navigator.permissions.query({ name: 'geolocation' }).then(function (p) { return p.state; }))"
	" .then(function (v) { r.perm = v; });"
	"r.notif = typeof Notification == 'undefined' ? 'none' : Notification.permission;"
	"var g = step(navigator.storage.estimate().then(function (q) { return q.quota > 0 ? 'ok' : 'zero'; }))"
	" .then(function (v) { r.quota = v; });"
	"r.beacon = navigator.sendBeacon('/beacon', 'b');"
	"var h = step(createImageBitmap(new ImageData(3, 2)).then(function (bm) { return bm.width + 'x' + bm.height; }))"
	" .then(function (v) { r.ibm = v; });"
	"try { var oc = new OffscreenCanvas(4, 4), ox = oc.getContext('2d'); ox.fillStyle = 'rgb(10,20,30)';"
	" ox.fillRect(0, 0, 4, 4); r.osc = Array.prototype.slice.call(ox.getImageData(1, 1, 1, 1).data, 0, 3).join(','); }"
	"catch (x) { r.osc = 'err'; }"
	"Promise.all([a, b, c, d, e, f, g, h]).then(done);"
	"setTimeout(function () { if (document.title == 'api') done(); }, 9000);"
	"</script></body></html>";

/*
 * The page of test_blink_jit: loops V8 compiles to machine code -- a
 * recursion and a sieve over a typed array -- and, when WebAssembly is
 * there, the module's loop. The title says whether the values were
 * right and the milliseconds of each ("none" without WebAssembly).
 */
LOCAL CONST char page_jit[] =
	"<!DOCTYPE html><html><head><title>jit</title></head><body><script>"
	"function fib(n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }"
	"function sieve(n) { var a = new Uint8Array(n + 1), c = 0;"
	" for (var i = 2; i <= n; i++) { if (!a[i]) { c++; for (var j = i * i; j <= n; j += i) a[j] = 1; } }"
	" return c; }"
	"var t0 = Date.now(), ok = fib(25) === 75025;"
	"for (var k = 0; k < 20; k++) ok = ok && sieve(100000) === 9592;"
	"var js = Date.now() - t0, w = 'none';"
	"if (typeof WebAssembly == 'object') {"
	" var e = new WebAssembly.Instance(new WebAssembly.Module(new Uint8Array([" WASM_BYTES "])), {}).exports;"
	" var t1 = Date.now();"
	" for (var k = 0; k < 50; k++) ok = ok && e.sum(100000) === 705082704;"
	" w = Date.now() - t1; }"
	"document.title = 'jit ' + (ok ? 'ok' : 'wrong') + ' ' + js + ' ' + w;"
	"</script></body></html>";

/* "/big": a large page: rows of text, links and boxes, then a script making objects */
LOCAL void srv_big( CONST SRV_REQ *r )
{
	char	row[256];
	INT	i;

	srv_put(r->s, "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
		      "Connection: close\r\n\r\n<!DOCTYPE html><html><head><title>big</title>"
		      "<style>.r{border:1px solid #888;margin:2px;padding:2px}.r b{color:#a00}</style>"
		      "</head><body><h1>大きな頁</h1>");
	for ( i = 0; i < BIG_ROWS; i++ ) {
		tm_sprintf((UB *)row, (UB *)"<div class=\"r\" id=\"r%d\"><b>行 %d</b> 日本語の文と "
			   "<a href=\"#r%d\">次の行へのリンク</a> とその続きの文。</div>\n", i, i, i + 1);
		srv_put(r->s, row);
	}
	srv_put(r->s, "<script>var a = []; for (var i = 0; i < 100000; i++) a.push({n: i, s: 'x' + i});"
		      "document.title = 'big ' + a.length + ' ' + document.querySelectorAll('div').length;"
		      "</script></body></html>");
}

/* "/csd": the redirect of the second site sets the cookie (no SameSite: Lax) */
LOCAL void srv_csd( CONST SRV_REQ *r )
{
	char	num[16];

	srv_put(r->s, "HTTP/1.1 302 Found\r\nLocation: /cse\r\nSet-Cookie: cst=");
	srv_num(num, csk_tag, 10);
	srv_put(r->s, num);
	srv_put(r->s, "; Path=/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
}

/* "/csq": whether the request carried the cookie */
LOCAL void srv_csq( CONST SRV_REQ *r )
{
	char	want[32];

	knl_strcpy(want, "cst=");
	srv_num(want + 4, csk_tag, 10);
	srv_put(r->s, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 10\r\nConnection: close\r\n\r\n");
	srv_put(r->s, find_text(r->req, r->n, want) >= 0 ? "cookie=yes" : "cookie=no ");
}

/* "/csf" and "/csx": the Sec-Fetch-Site the request carried, and whether it had an Origin */
LOCAL void srv_csf( CONST SRV_REQ *r )
{
	CONST char	*req = r->req;
	char		site[32];
	INT		n = r->n, at = find_text(req, n, "Sec-Fetch-Site:"), j = 0;

	if ( at >= 0 ) {
		for ( at += 15; at < n && req[at] == ' '; at++ ) ;
		while ( at < n && req[at] != '\r' && j < (INT)sizeof(site) - 3 ) site[j++] = req[at++];
	}
	site[j++] = ',';
	site[j++] = find_text(req, n, "Origin: http://127.0.0.1:18172") >= 0 ? 'o' : 'n';
	site[j] = '\0';
	srv_body_out(r->s, SRV_OK("text/plain") SRV_LEN, site, 0);
}

/* "/hst-slow": the body in two parts, the second 1.5 s after the first */
LOCAL void srv_hst_slow( CONST SRV_REQ *r )
{
	srv_put(r->s, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nTransfer-Encoding: chunked\r\n"
		      "Connection: close\r\n\r\n1\r\na\r\n");
	tk_dly_tsk(1500);
	srv_put(r->s, "1\r\nb\r\n0\r\n\r\n");
}

/* What the server answers for these tests (srv_one) */
EXPORT CONST SRV_ENT v8_srv_page[] = {
	SRV_BODY("/b", SRV_SAME, SRV_HTML "Set-Cookie: k=v1; Path=/\r\n", page_blink),
	SRV_TEXT("/b.css", "text/css", page_blink_css),
	SRV_DATA("/i.png", "image/png", img_png),
	SRV_DATA("/i.jpg", "image/jpeg", img_jpg),
	SRV_DATA("/i.gif", "image/gif", img_gif),
	SRV_DATA("/i.webp", "image/webp", img_webp),
	SRV_DATA("/img.png", "image/png", img_png),
	SRV_DATA("/img.jpg", "image/jpeg", img_jpg),
	SRV_CALL("/big.bmp", srv_big_bmp),
	SRV_CALL("/big", srv_big),
	SRV_PAGE("/w", page_wasm),
	SRV_PAGE("/j", page_jit),
	SRV_PAGE("/wk", page_worker),
	SRV_TEXT("/wk.js", "text/javascript", script_worker),
	SRV_PAGE("/if", page_iframe),
	SRV_PAGE("/ifc", page_iframe_child),
	SRV_PAGE("/api", page_api),
	SRV_PAGE("/sw", page_shared),
	SRV_TEXT("/sw.js", "text/javascript", script_shared),
	SRV_PAGE("/owl", page_owl),
	SRV_TEXT("/owl.js", "text/javascript", script_owl),
	SRV_PAGE("/glw", page_glw),
	SRV_TEXT("/glw.js", "text/javascript", script_glw),
	/* not a font Blink takes; what is looked at is that it is asked for */
	SRV_SAYS("/glw.woff2", SRV_SAME,
		 "HTTP/1.1 200 OK\r\nContent-Type: font/woff2\r\nContent-Length: 8\r\nConnection: close\r\n\r\nwOF2glw."),
	SRV_BODY("/csa", SRV_SAME, SRV_HTML "Content-Security-Policy: script-src 'nonce-aaa'\r\n", page_csa),
	SRV_BODY("/csb", SRV_SAME, SRV_HTML "Content-Security-Policy: script-src 'nonce-bbb'\r\n", page_csb),
	SRV_TEXT("/csb.js", "text/javascript", script_csb),
	/* a redirect whose CORS headers allow the page's origin; where it leads has none */
	SRV_SAYS("/csr", SRV_SAME, "HTTP/1.1 301 Moved Permanently\r\nLocation: http://127.0.0.1:18172/cst\r\n"
		 "Access-Control-Allow-Origin: http://127.0.0.1:18172\r\nAccess-Control-Allow-Credentials: true\r\n"
		 "Content-Length: 0\r\nConnection: close\r\n\r\n"),
	SRV_SAYS("/csc", SRV_SAME, "HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:18172/csd\r\nContent-Length: 0\r\n"
		 "Connection: close\r\n\r\n"),
	SRV_CALL("/csd", srv_csd),
	SRV_CALL("/csq", srv_csq),
	SRV_SAYS("/cst", SRV_SAME,
		 "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 3\r\nConnection: close\r\n\r\ncst"),
	SRV_CALL("/csf", srv_csf),
	SRV_CALL("/csx", srv_csf),
	SRV_PAGE("/hst", page_hist),
	SRV_TEXT("/hst.js", "text/javascript", script_hist),
	SRV_PAGE("/hst-a", "<!DOCTYPE html><title>a</title><p>a</p>"),
	SRV_PAGE("/hst-b", "<!DOCTYPE html><title>b</title><p>b</p>"),
	SRV_SAYS("/hst-r", SRV_SAME,
		 "HTTP/1.1 302 Found\r\nLocation: /hst-a\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"),
	SRV_SAYS("/hst-st", SRV_SAME, "HTTP/1.1 299 Funky Reason\r\nContent-Type: text/plain\r\nContent-Length: 2\r\n"
		 "Connection: close\r\n\r\nok"),
	SRV_CALL("/hst-slow", srv_hst_slow),
	SRV_TEXT("/fed.json", "application/json", "{\"accounts_endpoint\": \"/fed-accounts\", "
		 "\"id_assertion_endpoint\": \"/fed-token\", \"login_url\": \"/\"}"),
	SRV_TEXT("/fed-accounts", "application/json", "{\"accounts\": [{\"id\": \"u1\", \"name\": \"Alice\", "
		 "\"email\": \"alice@example.com\"}]}"),
	SRV_TEXT("/fed-token", "application/json", "{\"token\": \"tok123\"}"),
	SRV_BODY("/coi", SRV_SAME, SRV_HTML
		 "Cross-Origin-Opener-Policy: same-origin\r\nCross-Origin-Embedder-Policy: require-corp\r\n", page_coi),
	SRV_BODY("/coi-fy", SRV_SAME, SRV_OK("text/html") "Cross-Origin-Embedder-Policy: require-corp\r\n",
		 "<!DOCTYPE html><title>fy</title>"),
	SRV_TEXT("/coi-fn", "text/html", "<!DOCTYPE html><title>fn</title>"),
	SRV_BODY("/coi-yes", SRV_SAME, SRV_OK("image/svg+xml") "Cross-Origin-Resource-Policy: cross-origin\r\n", svg_dot),
	SRV_TEXT("/coi-no", "image/svg+xml", svg_dot),
	SRV_SAYS("/iwa-echo", SRV_SAME,
		 "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 7\r\nConnection: close\r\n\r\necho-ok"),
	SRV_SAYS("/beacon", SRV_SAME, "HTTP/1.1 204 No Content\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"),
	SRV_PAGE("/ms", page_session),
	SRV_PAGE("/cse", page_cse),
	SRV_PAGE("/api2", page_api2),
	SRV_PAGE("/api3", page_api3),
	SRV_TEXT("/opfsw.js", "application/javascript", page_opfsw),
	SRV_PAGE("/api4b", page_api4b),
	SRV_TEXT("/msew.js", "application/javascript", page_msew),
	SRV_PAGE("/tz", page_zone),
	SRV_PAGE("/ai", page_ai),
	SRV_PAGE("/iwa", page_iwa),
	SRV_PAGE("/aa", page_aa),
	SRV_PAGE("/face", page_face),
	SRV_PAGE("/api5", page_api5),
	SRV_PAGE("/sai", page_sai),
	SRV_TEXT("/pw.js", "application/javascript", page_pw),
	SRV_TEXT("/aw.js", "application/javascript", page_aw),
	SRV_PAGE("/api4", page_api4),
	SRV_DATA("/t.wasm", "application/wasm", wasm_bin),
	{ NULL }
};

#ifdef KT_BROWSER_BLINK

LOCAL CONST struct {
	CONST char	*path, *type;
	CONST UB	*data;
	SZ		size;
	UW		rgb;		/* the colour it is made of */
} page_imgs[] = {
	{ "/i.png",  "image/png",  img_png,  sizeof(img_png),  0x0000C8 },
	{ "/i.jpg",  "image/jpeg", img_jpg,  sizeof(img_jpg),  0xC86400 },
	{ "/i.gif",  "image/gif",  img_gif,  sizeof(img_gif),  0xC800C8 },
	{ "/i.webp", "image/webp", img_webp, sizeof(img_webp), 0x00A0A0 },
};
#define N_IMGS	( sizeof(page_imgs) / sizeof(page_imgs[0]) )

LOCAL INT	blink_box = -1, blink_bg = -1;	/* pixels found: 1 right, 0 wrong */
LOCAL INT	blink_img[N_IMGS];		/* the images' pixels: 1 right, 0 wrong */
LOCAL INT	blink_canvas = -1;		/* the canvas's */

#define BLINK_AT	( 3 + (INT)N_IMGS )	/* the box, the background, the images, the canvas */
#define BLINK_TITLE	"JS 42 k=v1; j=2 L0"

LOCAL void blink_check( CONST TS_UUID *page )
{
	PX_AT		at[BLINK_AT];
	CONST char	*name[BLINK_AT];
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		i, ok[BLINK_AT];

	for ( i = 0; i < (INT)N_IMGS; i++ ) blink_img[i] = -1;
	blink_canvas = -1;
	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	tm_printf((UB*)"  work area at %d,%d\n", wp.wleft, wp.wtop);
	/* the box and the background, exactly */
	at[0].x = 40 + 100;
	at[0].y = 150 + 50;
	at[0].rgb = 0x00C000;
	at[0].tol = 0;
	name[0] = "box";
	at[1].x = 400;
	at[1].y = 300;
	at[1].rgb = 0xF0F0FF;
	at[1].tol = 0;
	name[1] = "background";
	for ( i = 0; i < (INT)N_IMGS; i++ ) {
		/* the middle of the image, 64 by 64 from (300 + 80 i, 150); JPEG within 8 */
		at[2 + i].x = 300 + 80 * i + 32;
		at[2 + i].y = 150 + 32;
		at[2 + i].rgb = page_imgs[i].rgb;
		at[2 + i].tol = 8;
		name[2 + i] = page_imgs[i].path;
	}
	/* what the page's script drew on its canvas (64 by 64 at (620, 150)) */
	at[2 + N_IMGS].x = 620 + 32;
	at[2 + N_IMGS].y = 150 + 32;
	at[2 + N_IMGS].rgb = 0xFAA000;
	at[2 + N_IMGS].tol = 4;
	name[2 + N_IMGS] = "canvas";
	px_wait(&wp, at, BLINK_AT, PX_EVERY, ok, name, SCREEN_WAIT);
	blink_box = ok[0];
	blink_bg = ok[1];
	for ( i = 0; i < (INT)N_IMGS; i++ ) blink_img[i] = ok[2 + i];
	blink_canvas = ok[2 + N_IMGS];
}

/*
 * ブラウザ with Blink (make BROWSER=1 BROWSER_BLINK=1): the page "/b" of
 * the test's server is laid out and painted by Blink, and runs. Blink
 * must fetch the style sheet the page links (the server sees "/b" and
 * then "/b.css"); the box the page's own style places must be on the
 * screen in its colour where the page puts it, and the background the
 * linked sheet gives round it; the title the page ends with must
 * be the one the page's script set: "JS 42", then document.cookie with
 * the cookie the server set with the page and the one the script set
 * ("k=v1; j=2"), then what the script put in localStorage ("L0").
 */
EXPORT void test_blink( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n, i;
	BOOL	css = FALSE;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18082/b", &page) ) return;
	if ( !srv_start(HTTP_PORT + 2) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=" BLINK_TITLE "\nquit=60000\n", "/boot/BLINK.PPM",
				 blink_check), 0);
	srv_end();
	KT_ASSERT(srv_seen >= 2 && knl_strcmp(srv_path[0], "/b") == 0);
	for ( i = 1; i < srv_seen && i < SEEN_MAX; i++ ) {
		if ( knl_strcmp(srv_path[i], "/b.css") == 0 ) css = TRUE;
	}
	KT_ASSERT(css);
	KT_ASSERT_EQ(blink_box, 1);
	KT_ASSERT_EQ(blink_bg, 1);
	for ( i = 0; i < (INT)N_IMGS; i++ ) {
		KT_ASSERT_EQ(blink_img[i], 1);
	}
	KT_ASSERT_EQ(blink_canvas, 1);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"" BLINK_TITLE "\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * An image opened by itself (BROWSER_BLINK=1): a link to an image, or its
 * address, shows the image as a document of its own (the engine's image
 * document), not its bytes read as a page. "/img.png" and "/img.jpg"
 * (16 by 16 of one colour) must be drawn in the window at their own size;
 * "/big.bmp" (2000 by 1000, red on the left and blue on the right) is
 * shrunk to the window, so both halves are seen, and a click on its red
 * half shows it at its own size around the click, where only red is seen.
 */

LOCAL UW	img_want;			/* the colour looked for */
LOCAL INT	img_seen = -1, img_red = -1, img_blue = -1, img_red2 = -1, img_blue2 = -1;
LOCAL BOOL	img_click;			/* the check clicks and looks again */

/* The large image at its own size: as asserted, red over 1000 and blue under a twentieth of it */
LOCAL BOOL img_own_size( void *arg )
{
	PX_COUNT	*c = (PX_COUNT *)arg;

	c->out[0] = count_px(c->wp, BIG_LEFT, 8, 4);
	c->out[1] = count_px(c->wp, BIG_RIGHT, 8, 4);
	return (BOOL)( c->out[0] > 1000 && c->out[1] * 20 < c->out[0] );
}

LOCAL void image_check( CONST TS_UUID *page )
{
	static CONST UW	halves[2] = { BIG_LEFT, BIG_RIGHT };
	TS_UUID		win;
	T_OBWPOS	wp;
	PX_COUNT	c;
	SZ		asz = 0;
	ID		k;
	INT		cx, cy, t, got[2];

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	tm_printf((UB*)"  work area %d,%d-%d,%d; corner 0x%06x\n", wp.wleft, wp.wtop, wp.wright, wp.wbottom,
		  screen_px(wp.wleft + 2, wp.wtop + BAR_H + 2));
	/*
	 * The ready file is made once the page has loaded, not once its first
	 * frame is on the screen: the window's work area stays unpainted
	 * (black) until the renderer's first frame comes, which for the large
	 * image (decoded and scaled down on the processor) can take longer
	 * than the second waited. The image is looked for until it is drawn
	 * (the browser runs until the check is done, "quitwhen=").
	 */
	if ( !img_click ) {
		c.wp = &wp;
		c.rgb = &img_want;
		c.n = 1;
		c.out = got;
		c.tol = 8;
		c.step = 1;
		c.want = PX_SOME;
		t = screen_wait(px_counted, &c, SCREEN_WAIT);
		img_seen = got[0];
		tm_printf((UB*)"  0x%06x: %d pixels (%d ms more)\n", img_want, img_seen, ( t < 0 ) ? SCREEN_WAIT : t);
		return;
	}
	c.wp = &wp;
	c.rgb = halves;
	c.n = 2;
	c.out = got;
	c.tol = 8;
	c.step = 4;
	c.want = PX_SOME;
	t = screen_wait(px_counted, &c, SCREEN_WAIT);
	img_red = got[0];
	img_blue = got[1];
	tm_printf((UB*)"  shrunk: red %d, blue %d (%d ms more)\n", img_red, img_blue, ( t < 0 ) ? SCREEN_WAIT : t);
	/* a click on the red half, a quarter of the way across */
	cx = wp.wleft + ( wp.wright - wp.wleft ) / 4;
	cy = wp.wtop + BAR_H + ( wp.wbottom - wp.wtop - BAR_H ) / 2;
	hid_ev(HID_EV_MOVE, 0, cx, cy, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, cx, cy, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, cx, cy, 0, 0);
	/* shown at its own size around the click: red all over, hardly any blue */
	t = screen_wait(img_own_size, &c, SCREEN_WAIT);
	img_red2 = got[0];
	img_blue2 = got[1];
	tm_printf((UB*)"  its own size: red %d, blue %d (%d ms)\n", img_red2, img_blue2, ( t < 0 ) ? SCREEN_WAIT : t);
}

EXPORT void test_blink_image( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	i;
	static CONST char *const urls[2] = {
		"http://127.0.0.1:18112/img.png", "http://127.0.0.1:18112/img.jpg"
	};

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !srv_start(HTTP_PORT + 32) ) KT_SKIP("no network stack");
	img_click = FALSE;
	for ( i = 0; i < 2; i++ ) {
		if ( !make_page(urls[i], &page) ) break;
		img_want = page_imgs[i].rgb;
		img_seen = -1;
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=\nquit=40000\n", NULL, image_check), 0);
		/* 16 by 16 drawn at its own size (JPEG within 8 of its colour) */
		KT_ASSERT(img_seen >= 200 && img_seen <= 300);
		KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	}
	img_click = TRUE;
	if ( make_page("http://127.0.0.1:18112/big.bmp", &page) ) {
		/* the desktop takes the click and gives it to the window in front */
		if ( desk_up() ) {
			KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=\nquit=60000\n", "/boot/BIGIMG.PPM",
						 image_check), 0);
			desk_down();
		}
		KT_ASSERT(img_red > 1000 && img_blue > 1000);
		KT_ASSERT(img_red2 > 1000 && img_blue2 * 20 < img_red2);
		KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	}
	srv_end();
}

/*
 * What the engine holds in memory with a large page (BROWSER_BLINK=1):
 * "/big" has 3000 rows of text, links and boxes (about 400 KB) and a
 * script that makes 100,000 objects. The browser prints what its heaps
 * hold before and after collecting its garbage ("mem"); the process's
 * mapped memory is printed while it shows the page. The page must come
 * and its script run ("big 100000 3000").
 */
LOCAL void mem_check( CONST TS_UUID *page )
{
	T_RPRC	rp;
	ID	pid;
	TS_UUID	win;

	(void)page;
	pid = mem_pid;
	if ( pid > 0 && ts_ref_prc(pid, &rp) >= E_OK ) {
		tm_printf((UB*)"  the process maps %d KB\n", (INT)( rp.memsz / 1024 ));
	}
	if ( window_of(page, &win) ) (void)ob_del_obj(&win);
}

EXPORT void test_blink_mem( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18084/big", &page) ) return;
	if ( !srv_start(HTTP_PORT + 4) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "mem\nready=" BRREADY "\nquit=60000\n", NULL, mem_check), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"big 100000 3000\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * WebAssembly (BROWSER_BLINK=1), compiled to machine code: "/w"
 * compiles a module from the bytes in its script and calls it -- a sum,
 * two entries of a table, a store and a load in its memory, a loop of
 * 100,000 turns, a call that traps -- then compiles the same module from
 * "/t.wasm" as it comes. The title must say that WebAssembly is there and
 * what each call gave.
 */
EXPORT void test_blink_wasm( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18089/w", &page) ) return;
	if ( !srv_start(HTTP_PORT + 9) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=6000\n", NULL, NULL), 0);
	srv_end();
	KT_ASSERT_EQ(seen_count("/t.wasm"), 1);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"object 42 42 7 42 41 705082704 trap oob0,0,trap,trap s3\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Dedicated workers and Blobs (BROWSER_BLINK=1): "/wk" makes a worker
 * from a blob: URL it revokes at once; the worker loads "/wk.js" with
 * importScripts, takes a transferred ArrayBuffer of 1, 2, 3, 4 and a
 * second blob: URL, reads that with fetch and posts back. The title must
 * say the sum 10 of 4 bytes, that the page's buffer was emptied by the
 * transfer (0), the value of "/wk.js", the second Blob's text, and what
 * the page read: a Blob's text, a slice, the blob: URL with fetch, and a
 * response's body read back as a Blob.
 */
EXPORT void test_blink_worker( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18111/wk", &page) ) return;
	if ( !srv_start(HTTP_PORT + 31) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=10000\n", NULL, NULL), 0);
	srv_end();
	KT_ASSERT_EQ(seen_count("/wk.js"), 2);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"wk 10 4 0 lib7 blobtext abc world blobtext function\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Iframes (BROWSER_BLINK=1): "/if" holds "/ifc" (red) and an iframe made
 * from its srcdoc (blue). Both are drawn in their places, both post their
 * messages to the page, and the page reads the first one's title through
 * its document.
 */
LOCAL INT	ifr_red = -1, ifr_blue = -1;

LOCAL void iframe_check( CONST TS_UUID *page )
{
	static CONST PX_AT at[2] = {
		{ 100, 50, 0xC80000, 0 },	/* "/ifc" */
		{ 320, 50, 0x0000C8, 0 },	/* the srcdoc's */
	};
	static CONST char *CONST name[2] = { "iframe /ifc", "iframe srcdoc" };
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		ok[2];

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	/* looked at until both frames are drawn */
	px_wait(&wp, at, 2, PX_EVERY, ok, name, SCREEN_WAIT);
	ifr_red = ok[0];
	ifr_blue = ok[1];
}

EXPORT void test_blink_iframe( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18113/if", &page) ) return;
	if ( !srv_start(HTTP_PORT + 33) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=if child cm sd\nquit=60000\n", "/boot/IFRAME.PPM",
				 iframe_check), 0);
	srv_end();
	KT_ASSERT_EQ(seen_count("/ifc"), 1);
	KT_ASSERT_EQ(ifr_red, 1);
	KT_ASSERT_EQ(ifr_blue, 1);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"if child cm sd\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Shared workers (BROWSER_BLINK=1): "/sw" makes two SharedWorkers of the
 * same address and name; they are one worker (its script fetched once),
 * which answers each port with the number of its connection.
 */
EXPORT void test_blink_shared( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18119/sw", &page) ) return;
	if ( !srv_start(HTTP_PORT + 39) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=8000\n", NULL, NULL), 0);
	srv_end();
	KT_ASSERT_EQ(seen_count("/sw.js"), 1);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"sw a:1 b:2\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * MediaSession (BROWSER_BLINK=1): "/ms" sets its metadata and action
 * handlers; the menu's 〈メディア〉〈再生/一時停止〉 and 〈次の曲〉 ("menu="
 * lines) reach it as play (the session said it was paused) and
 * nexttrack.
 */
EXPORT void test_blink_session( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18124/ms", &page) ) return;
	if ( !srv_start(HTTP_PORT + 44) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=5000\nmenu=mplay\nmenu=mnext\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"ms play nexttrack\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * WebGL in a worker and long animation frames (BROWSER_BLINK=1): "/owl"
 * (see page_owl). The worker's OffscreenCanvas has a WebGL context whose
 * pixel reads back red (make GL=1: on ANGLE), and the page's two long
 * frames are told to its observer.
 */
EXPORT void test_blink_owl( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18169/owl", &page) ) return;
	if ( !srv_start(HTTP_PORT + 89) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=sup=true\nquitwhen=wgl=WebGL_1.0:255,0,0,255\n"
				 "quitwhen=loafd=ge50\nquitwhen=loafs=\nquit=60000\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "sup=true") > 0);
	KT_ASSERT(find_text(brmeta, n, "wgl=WebGL_1.0:255,0,0,255") > 0);
	KT_ASSERT(find_text(brmeta, n, "loafd=ge50") > 0);
	KT_ASSERT(find_text(brmeta, n, "loafs=") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * WebGL on several threads at once, and a web font (BROWSER_BLINK=1):
 * "/glw" (see page_glw). Each worker's context and the page's draw what
 * they were asked to (red, green) and link every program, and the
 * browser does not fault: with GL=1 the contexts of the workers have
 * native contexts of their own, and the C library's conversions of
 * numbers the shaders' translation makes on all the threads run one at
 * a time. Without GL=1 the workers' WebGL 2 is not there (none). Then
 * WebGL 2's fence signals (clientWaitSync polled from a timer) and a
 * link polled through KHR_parallel_shader_compile completes, with no
 * error left for getError: both are queries of the command buffer's own
 * targets, which ANGLE does not know (port/webgl/gl_angle.cc). The
 * font's first request is made from the HTTP cache alone, which does not
 * have it (ERR_CACHE_MISS); Blink asks again from the network, so the
 * server is asked for it. The page object's text has a line
 * "trace=exceptions" besides the address, which the browser takes as the
 * start-up line: the exception querySelector throws is told on the
 * console ("browser: api threw: Document.querySelector: ...").
 */
EXPORT void test_blink_glw( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	/* a line "trace=" in the page object's text traces as the start-up line does (on the console) */
	if ( !make_page_text("<p>http://127.0.0.1:18171/glw</p>\n<p>trace=exceptions</p>", &page) ) return;
	if ( !srv_start(HTTP_PORT + 91) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=font=done\nquitwhen=qs=SyntaxError\n"
				 "quitwhen=main=0,255,0,255\nquitwhen=mainn=many\nquitwhen=bad=0\n"
				 "quitwhen=w0=255,0,0,255:many:0:nofence:\nquitwhen=w1=\nquit=60000\n", NULL, NULL), 0);
	KT_ASSERT(asked_for("/glw.woff2", 100));
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "font=done") > 0);
	KT_ASSERT(find_text(brmeta, n, "qs=SyntaxError") > 0);
	KT_ASSERT(find_text(brmeta, n, "main=0,255,0,255") > 0);
	KT_ASSERT(find_text(brmeta, n, "mainn=many") > 0);
	KT_ASSERT(find_text(brmeta, n, "bad=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "w0=255,0,0,255:many:0:nofence:") > 0);
	/* a link polled through KHR_parallel_shader_compile completes */
	KT_ASSERT(find_text(brmeta, n, ":nodone") < 0);
	KT_ASSERT(find_text(brmeta, n, ":fail") < 0);
	if ( fs_stat("/boot/GLPROG.ELF", &st) >= EX_OK ) {
		/* WebGL 2's fence signals, and no query left an error for getError */
		KT_ASSERT(find_text(brmeta, n, "w1=255,0,0,255:many:0:sig:255,0,0,255:0:done:0") > 0 ||
			  find_text(brmeta, n, "w1=255,0,0,255:many:0:sig:255,0,0,255:0:noext:0") > 0);
	} else {
		KT_ASSERT(find_text(brmeta, n, "w1=none") > 0);
	}
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * A document's CSP and its own-origin requests (BROWSER_BLINK=1): "/csa"
 * and "/csb" (see page_csb). The second document is held to its own CSP
 * alone, not also to the one of the document before it in the window:
 * its scripts with its nonce run. A fetch() with redirect "manual" ends
 * at the redirect (an opaque redirect), checked by its CORS headers,
 * and what it leads to is never asked for. A fetch() and an
 * XMLHttpRequest to the page's own origin go as same-origin requests,
 * with an Origin as a POST has it, and are not refused by CORS.
 */
EXPORT void test_blink_csp( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18172/csa", &page) ) return;
	if ( !srv_start(HTTP_PORT + 92) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=10000\n", NULL, NULL), 0);
	KT_ASSERT(asked_for("/csb.js", 100));
	KT_ASSERT(asked_for("/csr", 100));
	KT_ASSERT(!asked_for("/cst", 100));
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "inl=ok") > 0);
	KT_ASSERT(find_text(brmeta, n, "ext=ok") > 0);
	KT_ASSERT(find_text(brmeta, n, "nonce=bbb") > 0);
	KT_ASSERT(find_text(brmeta, n, "attr=hidden") > 0);
	KT_ASSERT(find_text(brmeta, n, "man=opaqueredirect") > 0);
	KT_ASSERT(find_text(brmeta, n, "same=same-origin,o") > 0);
	KT_ASSERT(find_text(brmeta, n, "xhr=200:same-origin,o") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);

	/* a navigation redirected to another site keeps the cookie that site's redirect set */
	csk_tag = lag_now() | 1;
	if ( !make_page("http://localhost:18172/csc", &page) ) return;
	if ( !srv_start(HTTP_PORT + 92) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=cse cookie=yes\nquit=60000\n", NULL, NULL), 0);
	KT_ASSERT(asked_for("/csq", 100));
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "cse cookie=yes") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The session history of iframes, their navigations' timing, and what
 * comes over frames and in parts (BROWSER_BLINK=1): "/hst" (see
 * page_hist).
 */
EXPORT void test_blink_hist( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18170/hst", &page) ) return;
	if ( !srv_start(HTTP_PORT + 90) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=len1=1 \nquitwhen=len2=2 \nquitwhen=back1=ok\n"
				 "quitwhen=back2=/hst-a\nquitwhen=ntb=back_forward\nquitwhen=ntr=reload\nquitwhen=redir=1\n"
				 "quitwhen=st=299_Funky_Reason\nquitwhen=sm0=0 \nquitwhen=sm1=300\nquitwhen=wraf=number:true\n"
				 "quitwhen=prog=yes\nquit=60000\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "len1=1 ") > 0);
	KT_ASSERT(find_text(brmeta, n, "len2=2 ") > 0);
	KT_ASSERT(find_text(brmeta, n, "back1=ok") > 0);
	KT_ASSERT(find_text(brmeta, n, "back2=/hst-a") > 0);
	KT_ASSERT(find_text(brmeta, n, "ntb=back_forward") > 0);
	KT_ASSERT(find_text(brmeta, n, "ntr=reload") > 0);
	KT_ASSERT(find_text(brmeta, n, "redir=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "st=299_Funky_Reason") > 0);
	KT_ASSERT(find_text(brmeta, n, "sm0=0 ") > 0);
	KT_ASSERT(find_text(brmeta, n, "sm1=300") > 0);
	KT_ASSERT(find_text(brmeta, n, "wraf=number:true") > 0);
	KT_ASSERT(find_text(brmeta, n, "prog=yes") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Parts of 19 of the browser's list (BROWSER_BLINK=1): "/api2" -- a
 * WebSocketStream's echo, a PaymentRequest no method can pay, a passkey
 * made and signed in with (its two panels answered with Enter), and FedCM
 * with the server as the identity provider (its account chosen with
 * Enter).
 */
LOCAL void api2_check( CONST TS_UUID *page )
{
	INT	i;

	(void)page;
	for ( i = 0; i < 3; i++ ) {
		tk_dly_tsk(3000);
		type_key(0x28, 0);		/* 許可, 許可, 了解 (the account) */
	}
	tk_dly_tsk(3000);
}

EXPORT void test_blink_api2( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18126/api2", &page) ) return;
	if ( !srv_start(HTTP_PORT + 46) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=24000\n", NULL, api2_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "wss=hi") > 0);
	KT_ASSERT(find_text(brmeta, n, "pay=false,NotSupportedError") > 0);
	KT_ASSERT(find_text(brmeta, n, "pk=public-key,-7,true") > 0);
	KT_ASSERT(find_text(brmeta, n, "fed=tok123") > 0);
	KT_ASSERT_EQ(seen_count("/fed-token"), 1);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The time zone (BROWSER_BLINK=1): the browser starts in the system's,
 * Asia/Tokyo; while it runs, the zone is set to New York (as ユーザ環境
 * 設定 sets it), and within the few seconds the browser takes to look
 * again the page's dates and Intl are in it, with its summer time (-240
 * in July). Then the zone as it was.
 */
LOCAL void zone_check( CONST TS_UUID *page )
{
	(void)page;
	tk_dly_tsk(2000);
	KT_ASSERT_ER(dt_setsyszone("America/New_York", -300), E_OK);
	tk_dly_tsk(6000);
}

EXPORT void test_blink_zone( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	char	was[DT_ZONE_MAX];
	INT	z0 = 0, n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18147/tz", &page) ) return;
	if ( !srv_start(HTTP_PORT + 67) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	(void)dt_getsystz(&z0);
	if ( dt_getsyszone(was, sizeof(was)) < 0 ) was[0] = '\0';
	KT_ASSERT_ER(dt_setsyszone("Asia/Tokyo", 540), E_OK);
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=10000\n", NULL, zone_check), 0);
	srv_end();
	(void)dt_setsyszone(was, z0);
	n = read_title();
	tm_printf((UB*)"  %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "tz Asia/Tokyo 540 America/New_York -240") >= 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * Cross-origin isolation (BROWSER_BLINK=1): "/coi" comes with COOP
 * same-origin and COEP require-corp, and has what an isolated page has;
 * an image of another origin loads only when its response allows it
 * (Cross-Origin-Resource-Policy).
 */
EXPORT void test_blink_coi( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18181/coi", &page) ) return;
	if ( !srv_start(HTTP_PORT + 101) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=coi=true sab=function wasmshared=true worker=true,42\n"
				 "quitwhen=corpyes=load corpno=error frameyes=fy frameno=null\n"
				 "quitwhen=idbq=ok idbv=2,s/t idbdel=ok end\nquit=60000\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	tm_printf((UB*)"  %s\n", brmeta);
	KT_ASSERT(find_text(brmeta, n, "coi=true sab=function wasmshared=true worker=true,42") > 0);
	KT_ASSERT(find_text(brmeta, n, "corpyes=load corpno=error frameyes=fy frameno=null") > 0);
	KT_ASSERT(find_text(brmeta, n, "idbq=ok idbv=2,s/t idbdel=ok end") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * More of the web's interfaces (BROWSER_BLINK=1): a click on "/api3"
 * (queryLocalFonts wants the user's activation) runs the page; the
 * permissions of the screens and of the fonts are given with Enter on
 * their panels.
 */
LOCAL void api3_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		x, y, i;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	tk_dly_tsk(1500);
	x = wp.wleft + 100;
	y = wp.wtop + BAR_H + 200;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	for ( i = 0; i < 2; i++ ) {
		tk_dly_tsk(3500);
		type_key(0x28, 0);		/* 許可: the screens, then the fonts */
	}
	tk_dly_tsk(3000);
}

EXPORT void test_blink_api3( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18133/api3", &page) ) return;
	if ( !srv_start(HTTP_PORT + 53) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=14000\n", NULL, api3_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "vr=false inline=visible ink=ok remote=disconnected avail=NotSupportedError login=ok pw=ok") > 0);
	KT_ASSERT(find_text(brmeta, n, "bk=in-b1,apart,cached,apart,b1 bkdel=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "fs=fs-data,a.txt,/d/a.txt") > 0);
	KT_ASSERT(find_text(brmeta, n, "screens=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "fonts=some") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * What the modules added last answer (BROWSER_BLINK=1): "/api4" finds the
 * plugins' lists, the storage of its top level document, the media
 * element's default audio output, the device orientation's events, a
 * PressureObserver told the processors' state, and a
 * MediaStreamTrackProcessor's frame of a canvas's stream. Its button is
 * pressed: the EyeDropper waits for a point (the message line asks for
 * one), and the press on the red box gives its colour. The origin private
 * file system: a file written and read back, listed, resolved, an entry
 * removed; a worker's sync access handle writes, reads, sizes and
 * truncates a file; in the next run both files are there, then removed.
 * A worker's MediaSource plays in the page's video through its handle.
 */
LOCAL void api4_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		x, y;

	if ( !window_of(page, &win) ) return;
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&wp, 0, sizeof(wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
	ob_cls_obj(k);
	if ( !title_came(&win, "clone=", 20000) ) not_came("the page's first answers");
	x = wp.wleft + 100;
	y = wp.wtop + BAR_H + 40;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	/* the EyeDropper waits: the message line asks for a point */
	if ( !msg_came("色を取る点", 15000) ) not_came("the message line asking for a point");
	x = wp.wleft + 60;
	y = wp.wtop + BAR_H + 130;
	hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
	hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
	if ( !title_came(&win, "eye=", 15000) ) not_came("the colour picked");
}

EXPORT void test_blink_api4( void )
{
	T_FSTAT	st;
	TS_UUID	page, page2;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18139/api4", &page) ) return;
	if ( !make_page("http://127.0.0.1:18139/api4b", &page2) ) {
		(void)ob_del_obj(&page);
		return;
	}
	if ( !srv_start(HTTP_PORT + 59) ) {
		(void)ob_del_obj(&page);
		(void)ob_del_obj(&page2);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=12000\n", NULL, api4_check), 0);
		desk_down();
	}
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "opfs=opfs text|a.txt:file|dir/a.txt|a.txt") > 0);
	KT_ASSERT(find_text(brmeta, n, "sah=hello sync:10:5") > 0);
	KT_ASSERT(find_text(brmeta, n, "wsb=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "wmse=played:64x48") > 0);
	KT_ASSERT(find_text(brmeta, n, "plugins=true:true:boolean") > 0);
	KT_ASSERT(find_text(brmeta, n, "dor=true:true") > 0);
	KT_ASSERT(find_text(brmeta, n, "enc=true:") > 0);
	KT_ASSERT(find_text(brmeta, n, "clone=HMAC:true") > 0);
	KT_ASSERT(find_text(brmeta, n, "sa=true") > 0);
	KT_ASSERT(find_text(brmeta, n, "sink=\"\"") > 0);
	KT_ASSERT(find_text(brmeta, n, "setsink=ok") > 0);
	KT_ASSERT(find_text(brmeta, n, "press=cpu:") > 0);
	KT_ASSERT(find_text(brmeta, n, "mstp=16x8") > 0);
	KT_ASSERT(find_text(brmeta, n, "eye=#c80000") > 0);
	KT_ASSERT_EQ(run_browser(&page2, "ready=" BRREADY "\nquitwhen=kept=opfs text|hello\nquitwhen=left=0\nquit=60000\n",
				 NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "kept=opfs text|hello") > 0);
	KT_ASSERT(find_text(brmeta, n, "left=0") > 0);
	KT_ASSERT(find_text(brmeta, n, "err=") < 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
	KT_ASSERT_ER(ob_del_obj(&page2), E_OK);
}

/*
 * The built-in AI (BROWSER_BLINK=1): "/ai" (see page_ai). The language
 * of a Japanese and an English sentence is told by CLD3; the models the
 * machine does not have are unavailable.
 */
EXPORT void test_blink_ai( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18159/ai", &page) ) return;
	if ( !srv_start(HTTP_PORT + 79) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=ld=available\nquitwhen=ja=ja:true\nquitwhen=en=en:true\n"
				 "quitwhen=tr=unavailable\nquitwhen=sum=unavailable\nquitwhen=lm=unavailable\nquitwhen=sc=\n"
				 "quitwhen=w=undefined,undefined,undefined\nquit=60000\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "ld=available") > 0);
	KT_ASSERT(find_text(brmeta, n, "ja=ja:true") > 0);
	KT_ASSERT(find_text(brmeta, n, "en=en:true") > 0);
	KT_ASSERT(find_text(brmeta, n, "tr=unavailable") > 0);
	KT_ASSERT(find_text(brmeta, n, "sum=unavailable") > 0);
	KT_ASSERT(find_text(brmeta, n, "lm=unavailable") > 0);
	KT_ASSERT(find_text(brmeta, n, "sc=NotSupportedError") > 0 || find_text(brmeta, n, "sc=NotAllowedError") > 0
		  || find_text(brmeta, n, "sc=InvalidStateError") > 0);
	/* the APIs Chrome 153 has only in origin trials */
	KT_ASSERT(find_text(brmeta, n, "w=undefined,undefined,undefined") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * What only an isolated web app has, given to an origin (BROWSER_BLINK=1):
 * "/iwa" (see page_iwa) with the "isolated=" line. Direct Sockets reach
 * the network both ways, and window.maximize() (its panel of the window
 * management answered with Enter) makes the window the screen's size.
 */
LOCAL INT	iwa_w, iwa_sw;

LOCAL void iwa_check( CONST TS_UUID *page )
{
	TS_UUID		win;
	T_OBWPOS	wp;
	SZ		asz = 0;
	ID		k;
	INT		x, y, was;

	tk_dly_tsk(3000);
	was = panels_up();			/* the panels before the page asks for any */
	if ( window_of(page, &win) ) {		/* the button pressed: the page may ask */
		k = ob_opn_obj(&win, OB_OP_READ);
		if ( k > 0 ) {
			knl_memset(&wp, 0, sizeof(wp));
			(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
			ob_cls_obj(k);
			x = wp.wleft + 30;
			y = wp.wtop + BAR_H + 18;
			hid_ev(HID_EV_MOVE, 0, x, y, 0, 0);
			hid_ev(HID_EV_BTN_DOWN, 0, x, y, 0, 0);
			hid_ev(HID_EV_BTN_UP, 0, x, y, 0, 0);
		}
	}
	tk_dly_tsk(2500);
	type_key(0x28, 0);		/* 許可: the windows */
	tk_dly_tsk(3000);
	if ( window_of(page, &win) ) {
	k = ob_opn_obj(&win, OB_OP_READ);
	if ( k > 0 ) {
		knl_memset(&wp, 0, sizeof(wp));
		(void)ob_rea_rec(k, OB_WR_PLACE, 0, &wp, sizeof(wp), &asz);
		ob_cls_obj(k);
		iwa_w = wp.right - wp.left;
		iwa_sw = wp.sw;
		tm_printf((UB *)"  the window %d wide, the screen %d\n", iwa_w, iwa_sw);
	}
	}
	/*
	 * 印刷 once its panel is up (one more than before the page asked):
	 * an Enter before it would be the page's, which presses the button
	 * again and sends a second job
	 */
	if ( !panel_came(was, 8000) ) tm_printf((UB *)"  no panel of 印刷 came\n");
	tk_dly_tsk(500);
	type_key(0x28, 0);		/* 印刷 */
	tk_dly_tsk(4000);
}

EXPORT void test_blink_iwa( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18162/iwa", &page) ) return;
	if ( !srv_start(HTTP_PORT + 82) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	iwa_w = iwa_sw = 0;
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=16000\nisolated=http://127.0.0.1:18162\n", NULL, iwa_check), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "has=true:function:function:function:function") > 0);
	KT_ASSERT(find_text(brmeta, n, "tcp=ok") > 0);
	KT_ASSERT(find_text(brmeta, n, "srv=ping") > 0);
	KT_ASSERT(find_text(brmeta, n, "udp=hi@127.0.0.1") > 0);
	KT_ASSERT(find_text(brmeta, n, "max=ok") > 0);
	KT_ASSERT(iwa_sw > 0 && iwa_w == iwa_sw);
	KT_ASSERT(find_text(brmeta, n, "prn=1:TessronOS") > 0);
	KT_ASSERT(find_text(brmeta, n, "iso_a4_210x297mm") > 0);
	KT_ASSERT(find_text(brmeta, n, "job=1") > 0);
	KT_ASSERT(find_text(brmeta, n, "jst=completed") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * WebGL's antialias (BROWSER_BLINK=1): "/aa" (see page_aa). With it, the
 * drawing buffer is multisampled (4 samples) and the triangle's edge is
 * blended; without, it is hard.
 */
EXPORT void test_blink_aa( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18163/aa", &page) ) return;
	if ( !srv_start(HTTP_PORT + 83) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=off=false,0,hard\nquit=60000\n", NULL, NULL), 0);
	srv_end();
	n = read_title();
	if ( fs_stat("/boot/GLPROG.ELF", &st) >= EX_OK ) {
		/* ANGLE on softpipe (make GL=1): Mesa's softpipe gives ANGLE no multisampling */
		KT_ASSERT(find_text(brmeta, n, "on=false,0,hard") > 0 || find_text(brmeta, n, "on=true,4,blended,filled") > 0);
	} else {
		KT_ASSERT(find_text(brmeta, n, "on=true,4,blended,filled") > 0);
	}
	KT_ASSERT(find_text(brmeta, n, "off=false,0,hard") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * What a page sees of the browser (BROWSER_BLINK=1): "/face" (see
 * page_face) says it on the console; the checks are what Chrome 153 on a
 * Linux desktop says.
 */
EXPORT void test_blink_face( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18153/face", &page) ) return;
	if ( !srv_start(HTTP_PORT + 73) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	if ( desk_up() ) {
		KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=face done\n"
					 "quitwhen=absent=false:undefined:false:undefined:undefined\nquitwhen=fonts=1:1:1:1\n"
					 "quitwhen=managed=object:function\nquit=60000\n", NULL, NULL), 0);
		desk_down();
	}
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "face done") > 0);
	/* what Chrome on Linux does not have, absent unless a "features=" line asks for it */
	KT_ASSERT(find_text(brmeta, n, "absent=false:undefined:false:undefined:undefined") > 0);
	/*
	 * The generic families of the 書体箱's faces: serif is Noto Serif JP
	 * and differs from sans-serif, monospace is Noto Sans Mono CJK JP and
	 * gives every Latin letter one width
	 */
	KT_ASSERT(find_text(brmeta, n, "fonts=1:1:1:1") > 0);
	/* navigator.managed is there, as in Chrome, for a page that is not a managed app too */
	KT_ASSERT(find_text(brmeta, n, "managed=object:function") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The modules of the fifth group (BROWSER_BLINK=1): "/api5" (see
 * page_api5). The check counts the green the paint worklet drew in its
 * box and reads the window's band, which shows the badge before the
 * title.
 */
LOCAL INT	api5_green = -1;
LOCAL BOOL	api5_badge;

typedef struct {
	TS_UUID		win;
	T_OBWPOS	wp;
	UB		j[512];		/* the window's attributes last read */
} API5_LOOK;

/* Whether the paint worklet's green is drawn and the window's name has the badge (as asserted) */
LOCAL BOOL api5_done( void *arg )
{
	API5_LOOK	*a = (API5_LOOK *)arg;
	SZ		asz = 0;
	ID		k;

	api5_green = count_px(&a->wp, 0x00A000, 8, 2);
	a->j[0] = '\0';
	k = ob_opn_obj(&a->win, OB_OP_ATRRD);
	if ( k > 0 ) {
		if ( ob_get_atr(k, a->j, sizeof(a->j) - 1, &asz) >= E_OK ) {
			a->j[asz] = '\0';
			api5_badge = find_text((char *)a->j, (INT)asz, "\"name\":\"(3) api5") >= 0;
		}
		ob_cls_obj(k);
	}
	return (BOOL)( api5_green > 300 && api5_badge );
}

LOCAL void api5_check( CONST TS_UUID *page )
{
	static API5_LOOK	a;
	SZ		asz = 0;
	ID		k;
	INT		t;

	api5_green = -1;
	api5_badge = FALSE;
	if ( !window_of(page, &a.win) ) return;
	k = ob_opn_obj(&a.win, OB_OP_READ);
	if ( k <= 0 ) return;
	knl_memset(&a.wp, 0, sizeof(a.wp));
	(void)ob_rea_rec(k, OB_WR_PLACE, 0, &a.wp, sizeof(a.wp), &asz);
	ob_cls_obj(k);
	t = screen_wait(api5_done, &a, SCREEN_WAIT);
	tm_printf((UB*)"  paint worklet's green: %d pixels (%d ms)\n", api5_green, ( t < 0 ) ? SCREEN_WAIT : t);
	tm_printf((UB*)"  window: %s\n", a.j);
}

EXPORT void test_blink_api5( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18148/api5", &page) ) return;
	if ( !srv_start(HTTP_PORT + 68) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquitwhen=pw=ok\nquitwhen=aws=object:function\n"
				 "quitwhen=aw=0.5:running\nquitwhen=sah=v1,v2,1,held,cached,directory,true,blobsa,sab:true\n"
				 "quitwhen=sens=NotReadableError\nquitwhen=sensors=function:function:function\n"
				 "quitwhen=badge=set\nquit=60000\nfeatures=AnimationWorklet\n", NULL, api5_check), 0);
	srv_end();
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "pw=ok") > 0);
	KT_ASSERT(api5_green > 300);
	KT_ASSERT(find_text(brmeta, n, "aws=object:function") > 0);
	KT_ASSERT(find_text(brmeta, n, "aw=0.5:running") > 0);
	/*
	 * the handle's BroadcastChannel is the first-party one: the frame's own
	 * (partitioned) channel of the same name does not hear it, as in Chrome
	 */
	KT_ASSERT(find_text(brmeta, n, "sah=v1,v2,1,held,cached,directory,true,blobsa,sab:true") > 0);
	KT_ASSERT(find_text(brmeta, n, "sens=NotReadableError") > 0);
	KT_ASSERT(find_text(brmeta, n, "sensors=function:function:function") > 0);
	KT_ASSERT(find_text(brmeta, n, "badge=set") > 0);
	KT_ASSERT(api5_badge);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The browser's services and Chromium's own parts the page asks
 * (BROWSER_BLINK=1): "/api" signs and checks with HMAC, encrypts and
 * decrypts with AES-GCM, compresses and decompresses with gzip, sends
 * between two BroadcastChannels, takes a Web Lock, queries a permission
 * ("prompt": no permission is given without asking the user), reads
 * Notification.permission ("default") and the storage quota, and sends a
 * beacon, which the server must see.
 */
EXPORT void test_blink_api( void )
{
	T_FSTAT	st;
	TS_UUID	page;
	INT	n;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18114/api", &page) ) return;
	if ( !srv_start(HTTP_PORT + 34) ) {
		(void)ob_del_obj(&page);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&page, "ready=" BRREADY "\nquit=10000\n", NULL, NULL), 0);
	srv_end();
	KT_ASSERT_EQ(seen_count("/beacon"), 1);
	n = read_title();
	KT_ASSERT(find_text(brmeta, n, "\"title\": \"api hmac=true aes=hello gz=zipzipzip bc=bm lock=Lexclusive"
				      " perm=prompt notif=default quota=ok beacon=true ibm=3x2 osc=10,20,30\"") > 0);
	KT_ASSERT_ER(ob_del_obj(&page), E_OK);
}

/*
 * The compilers to machine code in the browser (BROWSER_BLINK=1): "/j"
 * runs loops of JavaScript and of WebAssembly and puts how long they
 * took in its title; the browser is run once as it is and once with
 * V8 given --jitless ("v8=" line), where JavaScript is interpreted and
 * WebAssembly is not there. The values must be right both times, and
 * the JavaScript compiled must take less than half as long.
 */
LOCAL TS_UUID	jit_page_id;

LOCAL INT jit_title( INT *p_js, INT *p_wasm )
{
	CONST char	*key = "\"title\": \"jit ok ";
	INT		n = read_title(), k, v;

	k = find_text(brmeta, n, key);
	if ( k < 0 ) return -1;
	k += (INT)knl_strlen(key);
	for ( v = 0; brmeta[k] >= '0' && brmeta[k] <= '9'; k++ ) v = v * 10 + ( brmeta[k] - '0' );
	*p_js = v;
	if ( brmeta[k] == ' ' ) k++;
	if ( brmeta[k] >= '0' && brmeta[k] <= '9' ) {
		for ( v = 0; brmeta[k] >= '0' && brmeta[k] <= '9'; k++ ) v = v * 10 + ( brmeta[k] - '0' );
		*p_wasm = v;
	} else {
		*p_wasm = -1;
	}
	return 0;
}

EXPORT void test_blink_jit( void )
{
	T_FSTAT	st;
	INT	js = -1, wasm = -1, js0 = -1, wasm0 = -1;

	if ( fs_stat(SKPROG, &st) < EX_OK ) {
		KT_SKIP("the engine is not built (make BROWSER=1)");
	}
	if ( !make_page("http://127.0.0.1:18098/j", &jit_page_id) ) return;
	if ( !srv_start(HTTP_PORT + 18) ) {
		(void)ob_del_obj(&jit_page_id);
		KT_SKIP("no network stack");
	}
	KT_ASSERT_EQ(run_browser(&jit_page_id, "ready=" BRREADY "\nquit=3000\n", NULL, NULL), 0);
	KT_ASSERT_EQ(jit_title(&js, &wasm), 0);
	KT_ASSERT_EQ(run_browser(&jit_page_id, "ready=" BRREADY "\nquit=3000\nv8=--jitless\n", NULL, NULL), 0);
	KT_ASSERT_EQ(jit_title(&js0, &wasm0), 0);
	srv_end();
	tm_printf((UB*)"  machine code: JavaScript %d ms, WebAssembly %d ms; --jitless: JavaScript %d ms%s\n",
		  js, wasm, js0, ( wasm0 < 0 ) ? ", no WebAssembly" : "");
	KT_ASSERT(js >= 0 && wasm >= 0 && js0 > 0);
	KT_ASSERT(js * 2 < js0);
	KT_ASSERT_ER(ob_del_obj(&jit_page_id), E_OK);
}

#else
EXPORT void test_blink( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_wasm( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_worker( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_image( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_iframe( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_shared( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_session( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_owl( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_glw( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_csp( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_hist( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_api2( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_zone( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_coi( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_api3( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_api4( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_api5( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_face( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_ai( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_iwa( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_aa( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_api( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_jit( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}

EXPORT void test_blink_mem( void )
{
	KT_SKIP("the browser is built without Blink (BROWSER_BLINK=1)");
}
#endif
