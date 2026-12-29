/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	mediawr.c
 *	イメージ書込み: what the program (application/mediawr/mw_main.c, a
 *	process) asks of the desktop (DT_RQ_MEDIAWR, ts/dtreq.h;
 *	docs/design/11-desktop.md 11.39)
 *
 *	An image -- an object of the file's form, its bytes in record 1, as
 *	a disk image made by `make sd` or taken in from outside is -- is
 *	written over the whole of a medium put in: a USB disk ("uda") or an
 *	SD card that can be taken out ("sda"). The disks inside (NVMe, SATA,
 *	an eMMC, virtio) are never offered, nor is a disk the system runs
 *	from: the one of the system volume or of a mount outside FS_MEDIA_DIR
 *	(/boot). A medium a volume of which is attached or mounted is listed
 *	as in use and cannot be written until it is taken away. The rule is
 *	knl_blk_medium's (peripheral_kernel/fs/blkfile.c), which a block
 *	device file opened through /dev keeps to as well.
 *
 *	The desktop lists the media and their partitions as the rows the
 *	program shows, looks at the image and the medium chosen and keeps the
 *	plan, says in lines what will be done and what came of it, and does
 *	the plan -- for an administrator only -- in a task of its own: the
 *	whole disk opened alone (TD_EXCL: nothing of it is in use, nor is
 *	opened meanwhile), the image's bytes written from the first sector
 *	with a SHA-256 of them taken on the way, the device's cache emptied,
 *	and as many bytes read back and their SHA-256 compared. The task runs
 *	to its end whatever the program does, and stops at the next piece
 *	when it is asked to.
 *
 *	Each step is said on the console, "mediawr: ...", for the tests.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <tm/tmonitor.h>
#include <ts/wm.h>
#include <ts/ob.h>
#include <ts/fs.h>
#include <ts/blk.h>
#include <ts/uuid.h>
#include <ts/json.h>
#include <ts/dtreq.h>
#include <ts/tsfsblk.h>
#include "obj/ob_ext.h"
#include "../desktop/desktop.h"
#include "../../lib/yescrypt/sha256.h"
#include <ts/dlog.h>

#define MW_STACK	( 16 * 1024 )
#define MW_PRI		22		/* the task: below the desktop's */
#define MW_PIECE	( 1024 * 1024 )	/* bytes written or read in one request */
#define SECT		BLK_SECTOR_SIZE
#define LINE		DT_MW_LINE_MAX

#define MW_SETUP	0
#define MW_RUN		1
#define MW_DONE		2

/* A medium that may be written */
typedef struct {
	UB	name[L_DEVNM + 1];		/* "uda" */
	UB	what[LINE];			/* the words it is shown with: what it is and its product */
	UD	nsect;				/* sectors of 512 bytes */
	INT	nsub;				/* its partitions */
	BOOL	busy;				/* a volume of it attached or mounted */
	BOOL	protect;			/* the medium will not be written */
} MWDISK;

/* What will be done */
typedef struct {
	UB	disk[L_DEVNM + 1];
	UB	what[LINE];
	UD	nsect;
	TS_UUID	image;
	UB	iname[LINE];			/* the image's name */
	UD	bytes;				/* of the image */
} MWPLAN;

LOCAL MWDISK	*mw_disk = NULL;		/* as many as the device manager has (Kmalloc) */
LOCAL INT	mw_ndisk = 0;
LOCAL UB	(*mw_prow)[LINE] = NULL;	/* the partitions of one medium as rows (Kmalloc) */
LOCAL INT	mw_nprow = 0, mw_pdisk = -1;
LOCAL INT	mw_state = MW_SETUP;
LOCAL MWPLAN	mw_plan;
LOCAL BOOL	mw_planned = FALSE;
LOCAL UB	mw_ask[DT_MW_ROWS][LINE];
LOCAL INT	mw_nask = 0;

/* shared with the task */
LOCAL ID	mw_mtx = 0;
LOCAL ID	mw_dd = 0;			/* the whole disk, opened alone while the task runs */
LOCAL INT	mw_step = DT_MW_ST_CHECK;
LOCAL UD	mw_done_b = 0;
LOCAL BOOL	mw_over = FALSE, mw_stop = FALSE, mw_stopped = FALSE, mw_diff = FALSE;
LOCAL ER	mw_er = E_OK;
LOCAL INT	mw_failed = -1;			/* the step that failed */
LOCAL BOOL	mw_rescan = FALSE;		/* the partitions read again after the writing */
LOCAL UB	mw_sum_img[32], mw_sum_dev[32];

/* ---------------------------------------------------------------- words */

LOCAL BOOL same( CONST UB *a, CONST UB *b )
{
	INT	i;

	for ( i = 0; a[i] != 0 && a[i] == b[i]; i++ ) ;
	return (BOOL)( a[i] == b[i] );
}

/* s put after the n bytes of b (max with the nought), cut at a whole letter: the length then */
LOCAL INT put( UB *b, INT n, INT max, CONST char *s )
{
	while ( s != NULL && *s != 0 && n < max - 1 ) {
		b[n++] = (UB)*s++;
	}
	while ( n > 0 && s != NULL && *s != 0 && ( (UB)*s & 0xC0 ) == 0x80 ) {
		s--;
		n--;
	}
	b[n] = 0;
	return n;
}

LOCAL INT put_num( UB *b, INT n, INT max, UD v )
{
	char	t[24];
	INT	k = 0;

	do {
		t[k++] = (char)( '0' + v % 10 );
		v /= 10;
	} while ( v > 0 && k < 22 );
	while ( k > 0 && n < max - 1 ) {
		b[n++] = (UB)t[--k];
	}
	b[n] = 0;
	return n;
}

/* A size in bytes: KB below a megabyte, MB below a gigabyte, GB with one place above */
LOCAL INT put_size( UB *b, INT n, INT max, UD bytes )
{
	if ( bytes < ( 1ULL << 20 ) ) {
		n = put_num(b, n, max, ( bytes + 1023 ) >> 10);
		return put(b, n, max, "KB");
	}
	if ( bytes < ( 1ULL << 30 ) ) {
		n = put_num(b, n, max, bytes >> 20);
		n = put(b, n, max, ".");
		n = put_num(b, n, max, ( ( bytes & ( ( 1ULL << 20 ) - 1 ) ) * 10 ) >> 20);
		return put(b, n, max, "MB");
	}
	n = put_num(b, n, max, bytes >> 30);
	n = put(b, n, max, ".");
	n = put_num(b, n, max, ( ( bytes & ( ( 1ULL << 30 ) - 1 ) ) * 10 ) >> 30);
	return put(b, n, max, "GB");
}

LOCAL INT put_hex( UB *b, INT n, INT max, CONST UB *s, INT len )
{
	INT	i;

	for ( i = 0; i < len && n < max - 2; i++ ) {
		b[n++] = (UB)"0123456789abcdef"[s[i] >> 4];
		b[n++] = (UB)"0123456789abcdef"[s[i] & 15];
	}
	b[n] = 0;
	return n;
}

/* A partition's device: the disk's name and the number of its subunit, from 0 */
LOCAL void part_of( UB *out, CONST UB *disk, INT unit )
{
	INT	n = 0;
	char	t[8];
	INT	k = 0;

	while ( disk[n] != 0 && n < L_DEVNM - 3 ) {
		out[n] = disk[n];
		n++;
	}
	do {
		t[k++] = (char)( '0' + unit % 10 );
		unit /= 10;
	} while ( unit > 0 && k < 3 );
	while ( k > 0 ) out[n++] = (UB)t[--k];
	out[n] = 0;
}

/* ---------------------------------------------------------------- the media */

/*
 * One device looked at, by the rule a block device file keeps to as well
 * (knl_blk_medium, include/ts/blk.h): E_OK and *dk filled in for a
 * medium that may be written, else why not (said on the console)
 */
LOCAL ER disk_look( CONST UB *nm, INT nsub, MWDISK *dk )
{
	T_BLKMEDIUM	m;
	INT		n;
	ER		er;

	knl_memset(dk, 0, sizeof(*dk));
	(void)put(dk->name, 0, (INT)sizeof(dk->name), (CONST char *)nm);
	dk->nsub = nsub;
	er = knl_blk_medium(nm, &m);
	if ( er == E_OACV ) {
		DLOG(APP, (UB *)"mediawr: %s: the system's disk\n", nm);
		return er;
	}
	if ( er == E_NOSPT ) {
		DLOG(APP, (UB *)"mediawr: %s: not a medium put in\n", nm);
		return er;
	}
	if ( er == E_NOMDA ) {
		DLOG(APP, (UB *)"mediawr: %s: no medium of 512 byte sectors\n", nm);
		return er;
	}
	if ( er < E_OK ) {
		return er;
	}
	dk->nsub = m.nsub;
	dk->busy = m.busy;
	dk->nsect = m.nsect;
	dk->protect = m.protect;
	n = put(dk->what, 0, LINE, m.usb ? "USBのディスク" : "SDカード");
	if ( m.product[0] != 0 ) {
		n = put(dk->what, n, LINE, " ");
		(void)put(dk->what, n, LINE, (CONST char *)m.product);
	}
	DLOG(APP, (UB *)"mediawr: %s: %s, %ld sectors%s%s\n", nm, m.product, (D)dk->nsect,
	     dk->busy ? ", in use" : "", dk->protect ? ", protected" : "");
	return E_OK;
}

/* The media there are, read again */
LOCAL void list_disks( void )
{
	T_LDEV	*ld = NULL;
	MWDISK	*buf;
	INT	i, nl, na, k = 0;

	if ( mw_disk != NULL ) Kfree(mw_disk);
	mw_disk = NULL;
	mw_ndisk = 0;
	mw_pdisk = -1;
	for ( ;; ) {
		nl = tk_lst_dev(NULL, 0, 0);
		if ( nl <= 0 ) {
			DLOG(APP, (UB *)"mediawr: 0 media\n");
			return;
		}
		na = nl + 8;
		ld = (T_LDEV *)Kmalloc(sizeof(T_LDEV) * (SZ)na);
		if ( ld == NULL ) return;
		nl = tk_lst_dev(ld, 0, na);
		if ( nl >= 0 && nl < na ) break;
		Kfree(ld);
		ld = NULL;
		if ( nl < 0 ) return;
	}
	buf = (MWDISK *)Kmalloc(sizeof(MWDISK) * (SZ)( nl > 0 ? nl : 1 ));
	if ( buf == NULL ) {
		Kfree(ld);
		return;
	}
	for ( i = 0; i < nl; i++ ) {
		UB	nm[L_DEVNM + 1];

		knl_memcpy(nm, ld[i].devnm, L_DEVNM);
		nm[L_DEVNM] = 0;
		/* every whole disk is looked at, so that the system's is said to be left out */
		if ( !knl_blk_is_disk(nm, "ud") && !knl_blk_is_disk(nm, "sd") && !knl_blk_is_disk(nm, "vblk")
		  && !knl_blk_is_disk(nm, "nvme") && !knl_blk_is_disk(nm, "sata") ) {
			continue;
		}
		if ( disk_look(nm, ld[i].nsub, &buf[k]) >= E_OK ) k++;
	}
	Kfree(ld);
	if ( k == 0 ) {
		Kfree(buf);
	} else {
		mw_disk = buf;
		mw_ndisk = k;
	}
	DLOG(APP, (UB *)"mediawr: %d media\n", mw_ndisk);
}

/* The words a partition's kind is shown with */
LOCAL INT part_row( UB *t, INT max, CONST UB *dev, CONST char *head )
{
	T_FSPROBE	pr;
	INT		n;

	n = put(t, 0, max, head);
	n = put(t, n, max, (CONST char *)dev);
	n = put(t, n, max, "  ");
	if ( knl_fs_probe((CONST char *)dev, &pr) < E_OK ) {
		return put(t, n, max, "読めません");
	}
	n = put(t, n, max, ( pr.kind == FS_KIND_BLANK ) ? "空" : ( pr.kind == FS_KIND_UNKNOWN || pr.name[0] == 0 )
		? "形式不明" : (CONST char *)pr.name);
	if ( pr.label[0] != 0 ) {
		n = put(t, n, max, "  「");
		n = put(t, n, max, (CONST char *)pr.label);
		n = put(t, n, max, "」");
	}
	n = put(t, n, max, "  ");
	return put_size(t, n, max, pr.bytes);
}

/* The partitions of the medium at i as rows; the whole disk's when it has none */
LOCAL void list_parts( INT i )
{
	MWDISK	*dk;
	UB	dev[L_DEVNM + 1];
	INT	k, n;

	if ( mw_prow != NULL ) Kfree(mw_prow);
	mw_prow = NULL;
	mw_nprow = 0;
	mw_pdisk = i;
	if ( i < 0 || i >= mw_ndisk ) return;
	dk = &mw_disk[i];
	n = ( dk->nsub > 0 ) ? dk->nsub : 1;
	mw_prow = (UB (*)[LINE])Kmalloc((SZ)LINE * (SZ)n);
	if ( mw_prow == NULL ) return;
	if ( dk->nsub == 0 ) {
		(void)part_row(mw_prow[0], LINE, dk->name, "全体 ");
		mw_nprow = 1;
		return;
	}
	for ( k = 0; k < dk->nsub; k++ ) {
		part_of(dev, dk->name, k);
		(void)part_row(mw_prow[k], LINE, dev, "");
	}
	mw_nprow = dk->nsub;
}

/* A medium's row: what it is, its size, its partitions and whether it is in use */
LOCAL void disk_row( CONST MWDISK *dk, UB *t, INT max )
{
	INT	n;

	n = put(t, 0, max, (CONST char *)dk->what);
	n = put(t, n, max, "  ");
	n = put_size(t, n, max, dk->nsect * SECT);
	n = put(t, n, max, "  区画");
	n = put_num(t, n, max, (UD)dk->nsub);
	if ( dk->busy ) n = put(t, n, max, "  (使用中)");
	if ( dk->protect ) (void)put(t, n, max, "  (書込み禁止)");
}

/* ---------------------------------------------------------------- the image */

/*
 * Whether an object can be written as an image: an object of the file's
 * form (tessronos.file in its metadata; neither a symbolic link nor a
 * FIFO) whose record 1 holds the bytes. Its name in name, its bytes in
 * *p_bytes; why not in words in why.
 */
LOCAL BOOL image_look( CONST TS_UUID *u, UB *name, INT nmax, UD *p_bytes, CONST char **why )
{
	T_OBREF	r;
	T_JSON	root, ts, f, v;
	UB	*meta = NULL, *nm;
	INT	len;
	SZ	asz = 0, nl;
	ID	key;
	ER	er;
	BOOL	file = FALSE;

	name[0] = 0;
	*p_bytes = 0;
	*why = NULL;
	if ( ob_ref_obj(u, &r) < E_OK ) {
		*why = "イメージの実身が見つかりません。";
		return FALSE;
	}
	if ( ( nm = knl_ob_name(u, &nl, &er) ) != NULL ) {
		(void)put(name, 0, nmax, (CONST char *)nm);
		Kfree(nm);
	}
	len = knl_ob_meta_all(u, 0, &meta, NULL);
	if ( len > 0 && js_parse(meta, len, &root) >= E_OK && js_get(&root, "tessronos", &ts) >= E_OK
	  && js_get(&ts, "file", &f) >= E_OK ) {
		file = TRUE;
		if ( js_get(&f, "link", &v) >= E_OK && js_type(&v) == JS_STRING ) file = FALSE;
		if ( js_get(&ts, "fifo", &v) >= E_OK && js_type(&v) == JS_TRUE ) file = FALSE;
	}
	if ( meta != NULL ) Kfree(meta);
	if ( r.type != OB_T_STORAGE || r.nrec < 2 || !file ) {
		*why = "ファイルから取り込んだ実身(ディスクのイメージ)ではありません。";
		return FALSE;
	}
	key = ob_opn_obj(u, OB_OP_R);
	if ( key <= 0 ) {
		*why = "イメージの実身を開けません。";
		return FALSE;
	}
	er = ob_rea_rec(key, 1, 0, NULL, 0, &asz);
	(void)ob_cls_obj(key);
	if ( er < E_OK || asz <= 0 ) {
		*why = "イメージの実身は空です。";
		return FALSE;
	}
	*p_bytes = (UD)asz;
	return TRUE;
}

/* Whether the asker may read the object, by its own rights or by what was given to it (a drop) */
LOCAL BOOL may_read( ID pid, CONST TS_UUID *u )
{
	return (BOOL)( ( ( knl_ob_permit_on(u, knl_ob_crd_of(pid)) | knl_ob_granted(pid, u) ) & OB_OP_R ) == OB_OP_R );
}

/* ---------------------------------------------------------------- the plan */

LOCAL void ask_add( CONST UB *s )
{
	if ( mw_nask < DT_MW_ROWS ) {
		(void)put(mw_ask[mw_nask++], 0, LINE, (CONST char *)s);
	}
}

/* What is asked before the plan is done: the medium, its partitions that go, the image */
LOCAL void ask_lines( INT di )
{
	UB	t[LINE];
	INT	n, k, room;

	mw_nask = 0;
	ask_add((CONST UB *)"次の媒体の全体に、イメージを書き込みます。");
	n = put(t, 0, LINE, "媒体: ");
	n = put(t, n, LINE, (CONST char *)mw_plan.what);
	n = put(t, n, LINE, " (");
	n = put(t, n, LINE, (CONST char *)mw_plan.disk);
	n = put(t, n, LINE, ")、");
	(void)put_size(t, n, LINE, mw_plan.nsect * SECT);
	ask_add(t);
	list_parts(di);
	ask_add((CONST UB *)( ( mw_disk[di].nsub > 0 ) ? "いまある区画(すべて消えます):" : "いまの中身(消えます):" ));
	room = DT_MW_ROWS - mw_nask - 4;
	for ( k = 0; k < mw_nprow && k < room; k++ ) {
		n = put(t, 0, LINE, "    ");
		(void)put(t, n, LINE, (CONST char *)mw_prow[k]);
		ask_add(t);
	}
	if ( k < mw_nprow ) {
		n = put(t, 0, LINE, "    ほかに");
		n = put_num(t, n, LINE, (UD)( mw_nprow - k ));
		(void)put(t, n, LINE, "個の区画");
		ask_add(t);
	}
	n = put(t, 0, LINE, "イメージ: ");
	n = put(t, n, LINE, (CONST char *)mw_plan.iname);
	n = put(t, n, LINE, "、");
	(void)put_size(t, n, LINE, mw_plan.bytes);
	ask_add(t);
	ask_add((CONST UB *)"書き込んだあと、読み返して照合します。");
	ask_add((CONST UB *)"媒体の中身は元に戻せません。よければ〈書き込む〉を押してください。");
}

/* The plan looked at: 0 and kept when it can be done, else why not in t */
LOCAL INT plan( ID pid, CONST TS_UUID *img, CONST UB *dname, UB *t, INT max )
{
	CONST char	*why = NULL;
	MWDISK		dk;
	INT		i;
	UD		bytes;

	mw_planned = FALSE;
	t[0] = 0;
	if ( !may_read(pid, img) ) {
		(void)put(t, 0, max, "イメージの実身を読む権限がありません。");
		return 1;
	}
	if ( !image_look(img, mw_plan.iname, LINE, &bytes, &why) ) {
		(void)put(t, 0, max, why);
		return 2;
	}
	for ( i = 0; i < mw_ndisk && !same(mw_disk[i].name, dname); i++ ) ;
	/* the medium looked at again as it is now, whatever the list said */
	if ( i >= mw_ndisk || disk_look(mw_disk[i].name, mw_disk[i].nsub, &dk) < E_OK ) {
		(void)put(t, 0, max, "選んだ媒体には書き込めません。媒体の一覧を更新してください。");
		return 3;
	}
	mw_disk[i] = dk;
	if ( dk.busy ) {
		(void)put(t, 0, max, "この媒体は使用中です。ディスク操作の〈切り離し〉で外してください。");
		return 4;
	}
	if ( dk.protect ) {
		(void)put(t, 0, max, "この媒体は書込みが禁止されています。");
		return 5;
	}
	if ( ( bytes + SECT - 1 ) / SECT > dk.nsect ) {
		INT	n = put(t, 0, max, "媒体がイメージより小さいため書き込めません(イメージ ");

		n = put_size(t, n, max, bytes);
		n = put(t, n, max, "、媒体 ");
		n = put_size(t, n, max, dk.nsect * SECT);
		(void)put(t, n, max, ")。");
		return 6;
	}
	(void)put(mw_plan.disk, 0, (INT)sizeof(mw_plan.disk), (CONST char *)dk.name);
	(void)put(mw_plan.what, 0, LINE, (CONST char *)dk.what);
	mw_plan.nsect = dk.nsect;
	mw_plan.image = *img;
	mw_plan.bytes = bytes;
	ask_lines(i);
	mw_planned = TRUE;
	return 0;
}

/* ---------------------------------------------------------------- the task */

LOCAL void progress( INT step, UD done )
{
	tk_loc_mtx(mw_mtx, TMO_FEVR);
	mw_step = step;
	mw_done_b = done;
	tk_unl_mtx(mw_mtx);
}

LOCAL BOOL stopping( void )
{
	BOOL	s;

	tk_loc_mtx(mw_mtx, TMO_FEVR);
	s = mw_stop;
	tk_unl_mtx(mw_mtx);
	return s;
}

/* The image written from the first sector, its SHA-256 taken on the way */
LOCAL ER write_image( ID dd, UB *buf )
{
	SHA256_CTX	c;
	UD		at = 0, total = mw_plan.bytes;
	SZ		got, asz, len;
	ID		key;
	ER		er = E_OK;

	key = ob_opn_obj(&mw_plan.image, OB_OP_R);
	if ( key <= 0 ) {
		return ( key < 0 ) ? (ER)key : E_NOEXS;
	}
	SHA256_Init(&c);
	while ( at < total ) {
		if ( stopping() ) {
			er = E_ABORT;
			break;
		}
		len = ( total - at > MW_PIECE ) ? MW_PIECE : (SZ)( total - at );
		got = 0;
		er = ob_rea_rec(key, 1, (D)at, buf, len, &got);
		if ( er >= E_OK && got != len ) er = E_IO;		/* the record grew shorter meanwhile */
		if ( er < E_OK ) break;
		SHA256_Update(&c, buf, (size_t)len);
		if ( len % SECT != 0 ) {
			knl_memset(buf + len, 0, (size_t)( SECT - len % SECT ));
			len += SECT - len % SECT;
		}
		er = tk_swri_dev_d(dd, (D)( at / SECT ), buf, len, &asz);
		if ( er < E_OK ) break;
		at += (UD)len;
		if ( at > total ) at = total;
		progress(DT_MW_ST_WRITE, at);
	}
	(void)ob_cls_obj(key);
	SHA256_Final(mw_sum_img, &c);
	if ( er >= E_OK ) {
		(void)tk_swri_dev(dd, TDN_FLUSH, NULL, 0, &asz);
	}
	return er;
}

/* As many bytes read back from the medium, their SHA-256 */
LOCAL ER read_back( ID dd, UB *buf )
{
	SHA256_CTX	c;
	UD		at = 0, total = mw_plan.bytes;
	SZ		len, rlen, asz;
	ER		er = E_OK;

	SHA256_Init(&c);
	while ( at < total ) {
		if ( stopping() ) {
			er = E_ABORT;
			break;
		}
		len = ( total - at > MW_PIECE ) ? MW_PIECE : (SZ)( total - at );
		rlen = ( len + SECT - 1 ) / SECT * SECT;
		er = tk_srea_dev_d(dd, (D)( at / SECT ), buf, rlen, &asz);
		if ( er < E_OK ) break;
		SHA256_Update(&c, buf, (size_t)len);
		at += (UD)len;
		progress(DT_MW_ST_VERIFY, at);
	}
	SHA256_Final(mw_sum_dev, &c);
	return er;
}

LOCAL void worker( INT stacd, void *exinf )
{
	UB	*raw, *buf, hex[72];
	ID	dd = mw_dd;
	ER	er;
	INT	failed = -1, i;
	BOOL	diff = FALSE, rescan = FALSE;
	SZ	asz;

	(void)stacd;
	(void)exinf;
	raw = (UB *)Kmalloc(MW_PIECE + 4096);
	buf = ( raw == NULL ) ? NULL : (UB *)( ( (UBINT)raw + 4095 ) & ~(UBINT)4095 );
	if ( buf == NULL ) {
		er = E_NOMEM;
		failed = DT_MW_ST_CHECK;
		goto out;
	}
	progress(DT_MW_ST_WRITE, 0);
	er = write_image(dd, buf);
	if ( er < E_OK ) {
		failed = DT_MW_ST_WRITE;
		goto out;
	}
	(void)put_hex(hex, 0, (INT)sizeof(hex), mw_sum_img, 32);
	DLOG(APP, (UB *)"mediawr: written %ld bytes, sha256 %s\n", (D)mw_plan.bytes, hex);
	progress(DT_MW_ST_VERIFY, 0);
	er = read_back(dd, buf);
	if ( er < E_OK ) {
		failed = DT_MW_ST_VERIFY;
		goto out;
	}
	for ( i = 0; i < 32 && mw_sum_img[i] == mw_sum_dev[i]; i++ ) ;
	diff = (BOOL)( i < 32 );
	if ( diff ) {
		(void)put_hex(hex, 0, (INT)sizeof(hex), mw_sum_dev, 32);
		DLOG(APP, (UB *)"mediawr: read back differs, sha256 %s\n", hex);
		er = E_IO;
		failed = DT_MW_ST_VERIFY;
	} else {
		DLOG(APP, (UB *)"mediawr: verified\n");
	}
	/* the partitions written followed, where the driver can follow them in place */
	rescan = (BOOL)( tk_swri_dev(dd, TDN_PARTSCAN, NULL, 0, &asz) >= E_OK );
out:
	if ( raw != NULL ) Kfree(raw);
	tk_cls_dev(dd, 0);
	tk_loc_mtx(mw_mtx, TMO_FEVR);
	mw_dd = 0;
	mw_er = er;
	mw_failed = failed;
	mw_diff = diff;
	mw_rescan = rescan;
	mw_stopped = (BOOL)( er == E_ABORT );
	mw_over = TRUE;
	tk_unl_mtx(mw_mtx);
	if ( er == E_ABORT ) {
		DLOG(APP, (UB *)"mediawr: stopped at %ld bytes\n", (D)mw_done_b);
	}
	DLOG(APP, (UB *)"mediawr: over %d\n", (INT)er);
	tk_exd_tsk();
}

LOCAL ER run( ID pid, CONST TS_UUID *win )
{
	MWDISK	dk;
	T_CTSK	ct;
	ID	tid, dd;
	INT	i;

	if ( mw_state == MW_RUN ) {
		return E_BUSY;
	}
	if ( !mw_planned ) {
		return E_OBJ;
	}
	/* an administrator's: the password asked for, as DT_RQ_ADMIN asks */
	if ( !knl_ob_pid_admin(pid) ) {
		ER	er = dt_admin_ask(pid, (CONST UB *)"USBのディスクやSDカードの全体にイメージを書き込む", win);

		if ( er < E_OK ) {
			DLOG(APP, (UB *)"mediawr: refused %d\n", (INT)er);
			return er;
		}
	}
	/* the medium as it is now: the same one, not in use, and opened alone for as long as the task runs */
	for ( i = 0; i < mw_ndisk && !same(mw_disk[i].name, mw_plan.disk); i++ ) ;
	if ( i >= mw_ndisk || disk_look(mw_plan.disk, mw_disk[i].nsub, &dk) < E_OK
	  || dk.nsect != mw_plan.nsect || dk.busy || dk.protect ) {
		mw_planned = FALSE;
		return E_NOEXS;
	}
	dd = tk_opn_dev(mw_plan.disk, TD_UPDATE | TD_EXCL);
	if ( dd < E_OK ) {
		DLOG(APP, (UB *)"mediawr: %s cannot be opened alone: %d\n", mw_plan.disk, (INT)dd);
		return ( dd == E_BUSY ) ? E_BUSY : (ER)dd;
	}
	if ( mw_mtx <= 0 ) {
		T_CMTX	cm;

		cm.exinf = NULL;
		cm.mtxatr = TA_TFIFO;
		mw_mtx = tk_cre_mtx(&cm);
		if ( mw_mtx <= 0 ) {
			tk_cls_dev(dd, 0);
			return E_LIMIT;
		}
	}
	mw_dd = dd;
	mw_step = DT_MW_ST_CHECK;
	mw_done_b = 0;
	mw_over = mw_stop = mw_stopped = mw_diff = mw_rescan = FALSE;
	mw_er = E_OK;
	mw_failed = -1;
	knl_memset(mw_sum_img, 0, sizeof(mw_sum_img));
	knl_memset(mw_sum_dev, 0, sizeof(mw_sum_dev));

	ct.exinf = NULL;
	ct.tskatr = TA_HLNG | TA_RNG0;
	ct.task = (FP)worker;
	ct.itskpri = MW_PRI;
	ct.stksz = MW_STACK;
	tid = tk_cre_tsk(&ct);
	if ( tid <= 0 || tk_sta_tsk(tid, 0) < E_OK ) {
		if ( tid > 0 ) (void)tk_del_tsk(tid);
		mw_dd = 0;
		tk_cls_dev(dd, 0);
		return E_SYS;
	}
	mw_state = MW_RUN;
	mw_planned = FALSE;
	DLOG(APP, (UB *)"mediawr: started %s, %ld bytes\n", mw_plan.disk, (D)mw_plan.bytes);
	return E_OK;
}

/* The task followed: over, the state is that of what came of it */
LOCAL void follow( void )
{
	if ( mw_state == MW_RUN && mw_mtx > 0 ) {
		tk_loc_mtx(mw_mtx, TMO_FEVR);
		if ( mw_over ) mw_state = MW_DONE;
		tk_unl_mtx(mw_mtx);
	}
}

/* ---------------------------------------------------------------- the lines */

LOCAL INT percent( UD done, UD total )
{
	return ( total == 0 ) ? 100 : (INT)( done * 100 / total );
}

/* Line i of what is under way: how many lines there are */
LOCAL INT running_line( INT i, UB *t, INT max )
{
	UD	done;
	INT	step, n;

	tk_loc_mtx(mw_mtx, TMO_FEVR);
	done = mw_done_b;
	step = mw_step;
	tk_unl_mtx(mw_mtx);
	t[0] = 0;
	switch ( i ) {
	case 0:
		n = put(t, 0, max, ( step == DT_MW_ST_VERIFY ) ? "読み返して照合しています: "
			: ( step == DT_MW_ST_WRITE ) ? "書き込んでいます: " : "媒体を確かめています");
		if ( step != DT_MW_ST_CHECK ) {
			n = put_size(t, n, max, done);
			n = put(t, n, max, " / ");
			n = put_size(t, n, max, mw_plan.bytes);
			n = put(t, n, max, " (");
			n = put_num(t, n, max, (UD)percent(done, mw_plan.bytes));
			(void)put(t, n, max, "%)");
		}
		break;
	case 1:
		n = put(t, 0, max, "媒体: ");
		n = put(t, n, max, (CONST char *)mw_plan.what);
		n = put(t, n, max, " (");
		n = put(t, n, max, (CONST char *)mw_plan.disk);
		(void)put(t, n, max, ")");
		break;
	case 2:
		n = put(t, 0, max, "イメージ: ");
		(void)put(t, n, max, (CONST char *)mw_plan.iname);
		break;
	case 3:
		(void)put(t, 0, max, "〈中止〉で止められます。媒体は途中まで書かれた状態になります。");
		break;
	default:
		break;
	}
	return 4;
}

/* Line i of what came of it: how many lines there are */
LOCAL INT result_line( INT i, UB *t, INT max )
{
	INT	n;

	t[0] = 0;
	if ( mw_stopped ) {
		if ( i == 0 ) (void)put(t, 0, max, "書き込みを中止しました。");
		if ( i == 1 ) (void)put(t, 0, max, "媒体は途中まで書かれています。もう一度書き込むか、");
		if ( i == 2 ) (void)put(t, 0, max, "ディスク操作で区画を作り直してください。");
		return 3;
	}
	if ( mw_diff ) {
		switch ( i ) {
		case 0: (void)put(t, 0, max, "読み返した内容がイメージと一致しませんでした。"); break;
		case 1: n = put(t, 0, max, "イメージの SHA-256: "); (void)put_hex(t, n, max, mw_sum_img, 16); break;
		case 2: n = put(t, 0, max, "　　"); (void)put_hex(t, n, max, mw_sum_img + 16, 16); break;
		case 3: n = put(t, 0, max, "媒体の SHA-256: "); (void)put_hex(t, n, max, mw_sum_dev, 16); break;
		case 4: n = put(t, 0, max, "　　"); (void)put_hex(t, n, max, mw_sum_dev + 16, 16); break;
		case 5: (void)put(t, 0, max, "媒体が壊れているか、書いた内容を保てていないおそれがあります。"); break;
		default: break;
		}
		return 6;
	}
	if ( mw_er < E_OK ) {
		switch ( i ) {
		case 0:
			n = put(t, 0, max, ( mw_failed == DT_MW_ST_VERIFY ) ? "読み返しに失敗しました(エラー "
				: "書き込みに失敗しました(エラー ");
			n = put(t, n, max, "-");
			n = put_num(t, n, max, (UD)( -(INT)mw_er ));
			(void)put(t, n, max, ")。");
			break;
		case 1:
			(void)put(t, 0, max, "媒体が抜かれたか、読み書きできなくなったおそれがあります。");
			break;
		case 2:
			n = put(t, 0, max, "書けたのは ");
			n = put_size(t, n, max, mw_done_b);
			(void)put(t, n, max, " までです。");
			break;
		default:
			break;
		}
		return 3;
	}
	switch ( i ) {
	case 0: (void)put(t, 0, max, "書き込みと照合が終わりました。読み返した内容はイメージと一致しました。"); break;
	case 1:
		n = put(t, 0, max, "媒体: ");
		n = put(t, n, max, (CONST char *)mw_plan.what);
		n = put(t, n, max, " (");
		n = put(t, n, max, (CONST char *)mw_plan.disk);
		n = put(t, n, max, ")、書いた量 ");
		(void)put_size(t, n, max, mw_plan.bytes);
		break;
	case 2: n = put(t, 0, max, "SHA-256: "); (void)put_hex(t, n, max, mw_sum_img, 16); break;
	case 3: n = put(t, 0, max, "　　　　 "); (void)put_hex(t, n, max, mw_sum_img + 16, 16); break;
	case 4:
		(void)put(t, 0, max, mw_rescan ? "書き込んだ区画は、ディスク操作で接続できます。"
			  : "媒体を取り外してください。挿し直すと、書き込んだ区画が見えます。");
		break;
	default: break;
	}
	return 5;
}

/* ---------------------------------------------------------------- the requests */

EXPORT ER dt_mediawr_req( CONST T_DTREQ *rq, T_DTANS *an, ID pid )
{
	UB		t[LINE];
	CONST UB	*dname = dt_rq_word(rq, DT_TAIL_NAME, NULL);	/* the medium the request names */
	CONST char	*why = NULL;
	INT		i;
	UD		bytes;

	follow();
	switch ( rq->recno ) {
	case DT_MW_DISK:
		if ( rq->grab_x == 0 && mw_state != MW_RUN ) list_disks();
		an->how = (UINT)mw_ndisk;
		if ( rq->grab_x < 0 || rq->grab_x >= mw_ndisk ) return E_NOEXS;
		i = put(t, 0, LINE, (CONST char *)mw_disk[rq->grab_x].name);
		i = put(t, i, LINE, "\t");
		disk_row(&mw_disk[rq->grab_x], t + i, LINE - i);
		if ( mw_disk[rq->grab_x].busy ) an->flags |= DT_F_MW_BUSY;
		return dt_ans_cat(an, t, -1);
	case DT_MW_PART:
		if ( rq->grab_x < 0 || rq->grab_x >= mw_ndisk ) return E_NOEXS;
		if ( rq->grab_x != mw_pdisk || rq->grab_y == 0 ) list_parts(rq->grab_x);
		an->how = (UINT)mw_nprow;
		if ( rq->grab_y < 0 || rq->grab_y >= mw_nprow ) return E_NOEXS;
		return dt_ans_cat(an, mw_prow[rq->grab_y], -1);
	case DT_MW_IMAGE:
		if ( !may_read(pid, &rq->target) ) return E_OACV;
		if ( !image_look(&rq->target, t, LINE, &bytes, &why) ) {
			an->how = 1;
			DLOG(APP, (UB *)"mediawr: not an image: %s\n", why);
			return dt_ans_cat(an, (CONST UB *)why, -1);
		}
		an->how = 0;
		i = (INT)knl_strlen((CONST char *)t);
		i = put(t, i, LINE, "\t");
		(void)put_size(t, i, LINE, bytes);
		DLOG(APP, (UB *)"mediawr: image of %ld bytes\n", (D)bytes);
		return dt_ans_cat(an, t, -1);
	case DT_MW_PLAN:
		if ( mw_state == MW_RUN ) return E_BUSY;
		if ( dname == NULL ) return E_PAR;
		i = plan(pid, &rq->target, dname, t, LINE);
		DLOG(APP, (UB *)"mediawr: plan %s: %d\n", dname, i);
		an->how = (UINT)i;
		if ( i != 0 ) return dt_ans_cat(an, t, -1);
		an->look.w = mw_nask;
		return E_OK;
	case DT_MW_LINE:
		t[0] = 0;
		if ( rq->grab_x == DT_MW_L_ASK ) {
			an->how = (UINT)mw_nask;
			if ( rq->grab_y < 0 || rq->grab_y >= mw_nask ) return E_NOEXS;
			return dt_ans_cat(an, mw_ask[rq->grab_y], -1);
		} else if ( rq->grab_x == DT_MW_L_RESULT ) {
			if ( mw_state != MW_DONE ) return E_OBJ;
			an->how = (UINT)result_line(rq->grab_y, t, LINE);
		} else if ( rq->grab_x == DT_MW_L_RUN ) {
			if ( mw_state == MW_SETUP ) return E_OBJ;
			an->how = (UINT)running_line(rq->grab_y, t, LINE);
		} else {
			return E_PAR;
		}
		return ( t[0] != 0 ) ? dt_ans_cat(an, t, -1) : E_OK;
	case DT_MW_RUN:
		return run(pid, &rq->win);
	case DT_MW_STATE:
		if ( mw_mtx > 0 ) {
			tk_loc_mtx(mw_mtx, TMO_FEVR);
			an->how = (UINT)mw_step;
			an->look.h = percent(mw_done_b, mw_plan.bytes);
			tk_unl_mtx(mw_mtx);
		}
		if ( mw_state == MW_RUN ) an->flags |= DT_F_MW_RUN;
		if ( mw_state == MW_DONE ) {
			an->flags |= DT_F_MW_OVER;
			if ( mw_stopped ) an->flags |= DT_F_MW_STOPPED;
			if ( mw_diff ) an->flags |= DT_F_MW_DIFF;
			an->look.w = (INT)mw_er;
		}
		return E_OK;
	case DT_MW_STOP:
		if ( mw_state != MW_RUN || mw_mtx <= 0 ) return E_OBJ;
		tk_loc_mtx(mw_mtx, TMO_FEVR);
		mw_stop = TRUE;
		tk_unl_mtx(mw_mtx);
		DLOG(APP, (UB *)"mediawr: stop asked\n");
		return E_OK;
	default:
		return E_PAR;
	}
}
