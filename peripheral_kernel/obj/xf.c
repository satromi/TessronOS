/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	xf.c
 *	Files from outside taken in as real objects, and given out again
 *	(design 18.20)
 *
 *	A file is taken in as it is read: the first bytes say what kind of
 *	file it is (with the name's extension), the object is made, and the
 *	rest goes straight into record 1. What the file was -- its name,
 *	type, size, time and where it came from -- is written last, when the
 *	size is known, into the object's management information (its
 *	metadata, "tessronos.file"); record 0 is xmlTAD that shows the file,
 *	its lines for text and its name otherwise. An xmlTAD file is its own
 *	record 0, unchanged.
 */

#include <sys/machine.h>
#include "kernel.h"
#include <tk/tkernel.h>
#include <ts/ob.h>
#include <ts/obrec.h>
#include <ts/tad.h>
#include <ts/fs.h>
#include <ts/dt.h>
#include <ts/xf.h>
#include <ts/json.h>
#include <tm/tmonitor.h>
#include <ts/dlog.h>

/* bytes read or written at a time: a write of a record is made durable
   when it returns, so the fewer they are the less the medium waits (design 7.3) */
#define XF_CHUNK	( 4 * 1024 * 1024 )
#define XF_TAD_FIRST	( 256 * 1024 )		/* bytes an xmlTAD file is first gathered into; it grows */
#define XF_TEXT_MAX	( 256 * 1024 )		/* bytes of text shown line by line */
#define XF_REC0_MAX	( XF_TEXT_MAX * 2 + 4096 )
/*
 * What "tessronos.file" and the rest made here take besides the names
 * in them: a name or a source escaped takes at most six bytes a byte.
 */
#define XF_META_FIXED	4096
#define XF_FILE_ROOM(src)	( XF_META_FIXED + 6 * ( slen((src)->filename) + slen((CONST UB *)(src)->source) ) )

/*
 * What taking in does to the new object. Not its deletion: an object
 * the system owns may forbid that.
 */
#define XF_OPS		( OB_OP_R | OB_OP_WRITE | OB_OP_RECORD | OB_OP_ATRWR | OB_O_EXCL )	/* filled: not read half made */

/* ---------------------------------------------------------------- kinds */

#define K_TAD		1
#define K_ELF		2
#define K_FONT		3
#define K_DICT		4
#define K_IMAGE		5
#define K_TEXT		6
#define K_BINARY	7
#define K_ARCHIVE	8		/* a BTRON archive (書庫), opened by 書庫管理 */

typedef struct {
	CONST char	*ext;		/* lower case, with the dot */
	UINT		kind;
	CONST char	*mediatype;
} XFEXT;

LOCAL CONST XFEXT xf_ext[] = {
	{ ".xtad", K_TAD,	"application/x-xmltad" },
	{ ".elf",  K_ELF,	"application/x-elf" },
	{ ".ttf",  K_FONT,	"font/ttf" },
	{ ".otf",  K_FONT,	"font/otf" },
	{ ".ttc",  K_FONT,	"font/collection" },
	{ ".png",  K_IMAGE,	"image/png" },
	{ ".jpg",  K_IMAGE,	"image/jpeg" },
	{ ".jpeg", K_IMAGE,	"image/jpeg" },
	{ ".pic",  K_IMAGE,	"image/x-tessronos-picture" },
	{ ".txt",  K_TEXT,	"text/plain" },
	{ ".md",   K_TEXT,	"text/markdown" },
	{ ".csv",  K_TEXT,	"text/csv" },
	{ ".json", K_TEXT,	"application/json" },
	{ ".xml",  K_TEXT,	"application/xml" },
	{ ".html", K_TEXT,	"text/html" },
	{ ".c",    K_TEXT,	"text/x-c" },
	{ ".h",    K_TEXT,	"text/x-c" },
	{ ".py",   K_TEXT,	"text/x-python" },
	{ ".sh",   K_TEXT,	"text/x-shellscript" },
	{ ".log",  K_TEXT,	"text/plain" },
	{ ".dic",  K_DICT,	"application/x-dictionary" },
	{ ".bpk",  K_ARCHIVE,	"application/x-btron-archive" },
	{ ".pdf",  K_BINARY,	"application/pdf" },
};

#define NXFEXT	( (INT)( sizeof(xf_ext) / sizeof(xf_ext[0]) ) )

/* The record type of each kind's record 1 */
LOCAL UINT kind_rt( UINT kind )
{
	switch ( kind ) {
	case K_ELF:	return OB_RT_PROG;
	case K_FONT:	return OB_RT_FONT;
	case K_DICT:	return OB_RT_DICT;
	default:	return OB_RT_SYSDATA;
	}
}

LOCAL UB lower( UB c )
{
	return ( c >= 'A' && c <= 'Z' ) ? (UB)( c - 'A' + 'a' ) : c;
}

LOCAL INT slen( CONST UB *s )
{
	INT	n = 0;

	while ( s != NULL && s[n] != 0 ) n++;
	return n;
}

LOCAL BOOL same_nocase( CONST UB *a, CONST UB *b )
{
	INT	i;

	for ( i = 0; a[i] != 0 && b[i] != 0; i++ ) {
		if ( lower(a[i]) != lower(b[i]) ) return FALSE;
	}
	return (BOOL)( a[i] == 0 && b[i] == 0 );
}

/* Where the extension of a name starts (its dot), or the name's end */
LOCAL INT ext_at( CONST UB *name )
{
	INT	n = slen(name), i;

	for ( i = n - 1; i > 0; i-- ) {
		if ( name[i] == '.' ) return i;
		if ( name[i] == '/' ) break;
	}
	return n;
}

LOCAL CONST XFEXT *ext_of( CONST UB *name )
{
	INT	e = ext_at(name), i, k;

	for ( i = 0; i < NXFEXT; i++ ) {
		CONST char	*x = xf_ext[i].ext;

		for ( k = 0; x[k] != 0 && name[e + k] != 0 && lower(name[e + k]) == (UB)x[k]; k++ ) ;
		if ( x[k] == 0 && name[e + k] == 0 ) return &xf_ext[i];
	}
	return NULL;
}

/* What a file is, from its first bytes and then its name */
LOCAL UINT kind_of( CONST UB *name, CONST UB *head, INT n, CONST char **p_type )
{
	CONST XFEXT	*x = ext_of(name);
	INT		i = 0;

	/* xmlTAD: <tad, after a byte order mark, blanks or an XML declaration */
	if ( n >= 3 && head[0] == 0xEF && head[1] == 0xBB && head[2] == 0xBF ) i = 3;
	while ( i < n && ( head[i] == ' ' || head[i] == '\n' || head[i] == '\r' || head[i] == '\t' ) ) i++;
	if ( i + 5 < n && head[i] == '<' && head[i + 1] == '?' ) {
		while ( i + 1 < n && !( head[i] == '?' && head[i + 1] == '>' ) ) i++;
		for ( i += 2; i < n && ( head[i] == ' ' || head[i] == '\n' || head[i] == '\r' ); i++ ) ;
	}
	if ( i + 4 <= n && head[i] == '<' && head[i + 1] == 't' && head[i + 2] == 'a' && head[i + 3] == 'd' ) {
		*p_type = "application/x-xmltad";
		return K_TAD;
	}
	if ( n >= 4 && head[0] == 0x7F && head[1] == 'E' && head[2] == 'L' && head[3] == 'F' ) {
		*p_type = "application/x-elf";
		return K_ELF;
	}
	if ( n >= 4 && ( ( head[0] == 0 && head[1] == 1 && head[2] == 0 && head[3] == 0 )
		      || ( head[0] == 'O' && head[1] == 'T' && head[2] == 'T' && head[3] == 'O' )
		      || ( head[0] == 't' && head[1] == 't' && head[2] == 'c' && head[3] == 'f' ) ) ) {
		*p_type = ( x != NULL && x->kind == K_FONT ) ? x->mediatype : "font/ttf";
		return K_FONT;
	}
	if ( n >= 4 && head[0] == 0x89 && head[1] == 'P' && head[2] == 'N' && head[3] == 'G' ) {
		*p_type = "image/png";
		return K_IMAGE;
	}
	if ( n >= 2 && head[0] == 0xFF && head[1] == 0xD8 ) {
		*p_type = "image/jpeg";
		return K_IMAGE;
	}
	if ( x != NULL && x->kind != K_TAD && x->kind != K_ELF && x->kind != K_FONT ) {
		*p_type = x->mediatype;
		return x->kind;
	}
	*p_type = "application/octet-stream";
	return K_BINARY;
}

/* ---------------------------------------------------------------- text */

typedef struct {
	UB	*b;
	INT	at, max;
} BUF;

LOCAL void put( BUF *w, CONST char *s )
{
	while ( *s != 0 && w->at < w->max - 1 ) w->b[w->at++] = (UB)*s++;
	w->b[w->at] = 0;
}

LOCAL void put_n( BUF *w, UD v )
{
	char	d[24];
	INT	n = 0;

	do {
		d[n++] = (char)( '0' + v % 10 );
		v /= 10;
	} while ( v > 0 );
	while ( n > 0 && w->at < w->max - 1 ) w->b[w->at++] = (UB)d[--n];
	w->b[w->at] = 0;
}

/* Text inside an XML attribute or element */
LOCAL void put_xml( BUF *w, CONST UB *s, INT n )
{
	INT	i;

	for ( i = 0; i < n && s[i] != 0 && w->at < w->max - 8; i++ ) {
		switch ( s[i] ) {
		case '&':	put(w, "&amp;");	break;
		case '<':	put(w, "&lt;");		break;
		case '>':	put(w, "&gt;");		break;
		case '"':	put(w, "&quot;");	break;
		case '\r':	break;
		default:	w->b[w->at++] = s[i];	break;
		}
	}
	w->b[w->at] = 0;
}

/*
 * Text inside a JSON string, escaped as JSON escapes it: '"' and '\'
 * and every control letter (\u00XX, six bytes, as the room is counted)
 */
LOCAL void put_json( BUF *w, CONST UB *s, INT n )
{
	CONST char	*hex = "0123456789abcdef";
	INT		i;

	for ( i = 0; i < n && s[i] != 0 && w->at < w->max - 8; i++ ) {
		if ( s[i] == '"' || s[i] == '\\' ) {
			w->b[w->at++] = '\\';
			w->b[w->at++] = s[i];
		} else if ( s[i] < 0x20 ) {
			w->b[w->at++] = '\\';
			w->b[w->at++] = 'u';
			w->b[w->at++] = '0';
			w->b[w->at++] = '0';
			w->b[w->at++] = (UB)hex[s[i] >> 4];
			w->b[w->at++] = (UB)hex[s[i] & 15];
		} else {
			w->b[w->at++] = s[i];
		}
	}
	w->b[w->at] = 0;
}

/* The time as ISO 8601 in UTC */
LOCAL void put_time( BUF *w, D t )
{
	TS_TM	tm;
	char	s[32];
	TS_TIME	tt = t;

	if ( dt_gmtime(&tt, &tm) >= E_OK
	  && dt_strftime(s, sizeof(s), "%Y-%m-%dT%H:%M:%SZ", &tm) > 0 ) {
		put(w, s);
	}
}

/* ---------------------------------------------------------------- taking in */

/* "tessronos.file": what the file was */
LOCAL void put_file( BUF *w, CONST T_XFSRC *src, CONST char *type, UD size, CONST UB *link )
{
	put(w, "{\"name\":\"");
	put_json(w, src->filename, slen(src->filename));
	if ( link != NULL ) {
		put(w, "\",\"link\":\"");	/* a symbolic link: where it leads (objfs follows it) */
		put_json(w, link, slen(link));
	}
	put(w, "\",\"mediatype\":\"");
	put(w, type);
	put(w, "\",\"size\":");
	put_n(w, size);
	if ( src->mtime > 0 ) {
		put(w, ",\"mtime\":\"");
		put_time(w, src->mtime);
		put(w, "\"");
	}
	put(w, ",\"source\":\"");
	put_json(w, (CONST UB *)( ( src->source != NULL ) ? src->source : "" ),
		 slen((CONST UB *)src->source));
	put(w, "\"}");
}

/*
 * The object's metadata when it is made: its name, the records it has,
 * and "tessronos.file". The size is written again once the whole file has
 * been read (meta_again).
 */
/*
 * What an ELF program is for, from its first bytes: the architecture by
 * e_machine ("aarch64", "x86_64"), and its ABI -- "tessronos-1" when a
 * note of type NT_TESSRONOS_ABI named "TessronOS" is in it (the brand
 * every program the system builds carries, etc/linker), "linux" when
 * there is none (design 5.10.2). The note is the image's first, so it is
 * within the first bytes read; one past them is not looked for.
 */
#define EM_AARCH64_	183
#define EM_X86_64_	62
#define PT_NOTE_	4
#define NT_TESSRONOS_ABI 1

LOCAL UD rd_le( CONST UB *p, INT n )
{
	UD	v = 0;

	while ( n-- > 0 ) v = ( v << 8 ) | p[n];
	return v;
}

LOCAL void elf_brand( CONST UB *h, INT n, CONST char **p_arch, CONST char **p_abi )
{
	UD	phoff, off, end, nsz, dsz, typ;
	INT	phent, phnum, i;
	UINT	mach;

	*p_arch = "";
	*p_abi = "linux";
	if ( h == NULL || n < 64 || h[4] != 2 || h[5] != 1 ) return;	/* ELFCLASS64, little endian */
	mach = (UINT)rd_le(h + 18, 2);
	*p_arch = ( mach == EM_AARCH64_ ) ? "aarch64" : ( mach == EM_X86_64_ ) ? "x86_64" : "";
	phoff = rd_le(h + 32, 8);
	phent = (INT)rd_le(h + 54, 2);
	phnum = (INT)rd_le(h + 56, 2);
	if ( phent < 56 ) return;
	for ( i = 0; i < phnum && phoff + (UD)( i + 1 ) * (UD)phent <= (UD)n; i++ ) {
		CONST UB *ph = h + phoff + (UD)i * (UD)phent;

		if ( rd_le(ph, 4) != PT_NOTE_ ) continue;
		off = rd_le(ph + 8, 8);
		end = off + rd_le(ph + 32, 8);
		if ( end > (UD)n || end < off ) continue;
		while ( off + 12 <= end ) {
			nsz = rd_le(h + off, 4);
			dsz = rd_le(h + off + 4, 4);
			typ = rd_le(h + off + 8, 4);
			if ( nsz > end || dsz > end ) break;
			if ( typ == NT_TESSRONOS_ABI && nsz == 10 && off + 12 + 10 <= end ) {
				CONST char	*nm = "TessronOS";
				INT		k;

				for ( k = 0; k < 10 && h[off + 12 + (UD)k] == (UB)nm[k]; k++ ) ;
				if ( k == 10 ) {
					*p_abi = "tessronos-1";
					return;
				}
			}
			off += 12 + ( ( nsz + 3 ) & ~(UD)3 ) + ( ( dsz + 3 ) & ~(UD)3 );
		}
	}
}

/*
 * The value of "tessronos.exec" for a file's bytes, record 1, from their
 * first bytes: an ELF program's architecture and ABI (elf_brand), and
 * what it is -- an ELF image, a script run by the interpreter its "#!"
 * line names, or other bytes, which have no arch and the ABI "linux".
 */
LOCAL void put_exec( BUF *w, CONST UB *h, INT n )
{
	CONST char	*arch, *abi, *type;

	elf_brand(h, n, &arch, &abi);
	type = ( h != NULL && n >= 4 && h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F' )
		? "application/x-elf"
	     : ( h != NULL && n >= 2 && h[0] == '#' && h[1] == '!' ) ? "text/x-shellscript"
	     : "application/octet-stream";
	put(w, "{\"record\":1,\"type\":\"");
	put(w, type);
	put(w, "\",\"arch\":\"");
	put(w, arch);
	put(w, "\",\"abi\":\"");
	put(w, abi);
	put(w, "\"}");
}

LOCAL INT meta_of( BUF *w, CONST T_XFSRC *src, UINT kind, CONST char *type, BOOL has1,
		   UD size, CONST UB *head, INT nhead, CONST UB *link )
{
	INT	e = ext_at(src->filename);

	w->at = 0;
	put(w, "{\"name\":\"");
	put_json(w, src->filename, e);
	put(w, "\",\"relationship\":[],\"linktype\":false,\"refCount\":1,\"recordCount\":");
	put(w, has1 ? "2" : "1");
	/* a link is shown, not edited: what it holds is where it leads */
	put(w, ( link != NULL ) ? ",\"editable\":false,\"deletable\":true,\"readable\":true,\"applist\":"
			      : ",\"editable\":true,\"deletable\":true,\"readable\":true,\"applist\":");
	/* an archive opens in 書庫管理, which reads its book from record 1 */
	put(w, ( kind == K_TAD || kind == K_TEXT ) ? "{\"basic-text-editor\":{\"defaultOpen\":true}}"
	       : ( kind == K_ARCHIVE ) ? "{\"archive-manager\":{\"name\":\"書庫管理\",\"defaultOpen\":true}}" : "{}");
	put(w, ",\"tessronos\":{\"file\":");
	put_file(w, src, type, size, link);
	put(w, ",\"records\":[{\"n\":0,\"rt\":1}");
	if ( has1 ) {
		put(w, ",{\"n\":1,\"rt\":");
		put_n(w, kind_rt(kind));
		put(w, "}");
	}
	put(w, "]");
	if ( kind == K_ELF ) {
		put(w, ",\"exec\":");
		put_exec(w, head, nhead);
	}
	if ( src->tessronos != NULL && src->tessronos[0] != 0 ) {
		put(w, ",");
		put(w, src->tessronos);
	}
	put(w, "}}");
	return ( w->at < w->max - 1 ) ? w->at : -1;
}

LOCAL ER make_object( CONST T_XFSRC *src, UINT kind, CONST char *type, BOOL has1, CONST UB *head, INT nhead,
		      UD size, CONST TS_UUID *near, CONST UB *link, TS_UUID *p_uuid )
{
	T_OBCRE		c;
	BUF		w;
	INT		n;
	ER		er;
	CONST char	*app;
	UB		*ico;
	SZ		isz = 0;

	/* as large as the names and the members given make it */
	w.max = XF_FILE_ROOM(src)
	      + ( ( src->tessronos != NULL ) ? slen((CONST UB *)src->tessronos) : 0 )
	      + ( ( link != NULL ) ? 6 * slen(link) + 16 : 0 );
	w.b = (UB *)Kmalloc((SZ)w.max);
	if ( w.b == NULL ) {
		return E_NOMEM;
	}
	n = meta_of(&w, src, kind, type, has1, size, head, nhead, link);
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = w.b;
	c.jsonsz = ( n > 0 ) ? n : 0;
	c.prt = src->prt;
	if ( near != NULL ) c.near = *near;

	/* the icon of the template of the program it opens in, as one made from that template has */
	app = ( kind == K_TAD || kind == K_TEXT ) ? "basic-text-editor"
	    : ( kind == K_ARCHIVE ) ? "archive-manager" : NULL;
	ico = ( app != NULL ) ? knl_obj_app_icon((CONST UB *)app, &isz) : NULL;
	c.icon = ico;
	c.iconsz = ( ico != NULL ) ? isz : 0;

	er = ( n > 0 ) ? ob_cre_obj(&c, p_uuid) : E_LIMIT;
	if ( er == E_PAR && ico != NULL ) {
		c.icon = NULL;			/* an icon the store refuses does not keep the file out */
		c.iconsz = 0;
		er = ob_cre_obj(&c, p_uuid);
	}
	if ( ico != NULL ) {
		Kfree(ico);
	}
	Kfree(w.b);
	return er;
}

/*
 * "tessronos.file" written again, the size now known. Only that member is
 * replaced: what the store added when the object was made (its dates)
 * is kept as it is.
 */
LOCAL ER meta_again( ID key, CONST T_XFSRC *src, CONST char *type, UD size )
{
	T_JSON	root, tf, f;
	UB	*old = NULL;
	BUF	w;
	SZ	olen = 0;
	INT	at, n;
	ER	er;

	/* the metadata whole, and room for it with "tessronos.file" written again */
	n = knl_ob_atr_all(key, 0, &old, NULL);
	olen = ( n > 0 ) ? (SZ)n : 0;
	w.at = 0;
	w.max = (INT)olen + XF_FILE_ROOM(src);
	w.b = ( n >= 0 ) ? (UB *)Kmalloc((SZ)w.max) : NULL;
	er = ( n < 0 ) ? (ER)n : ( w.b == NULL ) ? E_NOMEM : E_OK;
	if ( er >= E_OK && ( js_parse(old, (INT)olen, &root) < E_OK
			  || js_get(&root, "tessronos", &tf) < E_OK || js_type(&tf) != JS_OBJECT ) ) {
		er = E_OBJ;
	}
	if ( er >= E_OK && js_get(&tf, "file", &f) >= E_OK ) {
		at = (INT)( f.s - old );
		knl_memcpy(w.b, old, at);
		w.at = at;
		put_file(&w, src, type, size, NULL);
		for ( at += f.len; at < (INT)olen && w.at < w.max - 1; at++ ) w.b[w.at++] = old[at];
		er = ( w.at < w.max - 1 ) ? ob_set_atr(key, w.b, w.at) : E_LIMIT;
	} else if ( er >= E_OK ) {
		/* none yet (a copy of a file): the first member of "tessronos" */
		BOOL	more = FALSE;
		INT	k;

		for ( k = 1; k < tf.len - 1; k++ ) {
			UB	c = tf.s[k];

			if ( c != ' ' && c != '\t' && c != '\n' && c != '\r' ) more = TRUE;
		}
		at = (INT)( tf.s - old ) + 1;
		knl_memcpy(w.b, old, at);
		w.at = at;
		put(&w, "\"file\":");
		put_file(&w, src, type, size, NULL);
		if ( more ) put(&w, ",");
		for ( ; at < (INT)olen && w.at < w.max - 1; at++ ) w.b[w.at++] = old[at];
		er = ( w.at < w.max - 1 ) ? ob_set_atr(key, w.b, w.at) : E_LIMIT;
	}
	if ( old != NULL ) Kfree(old);
	if ( w.b != NULL ) Kfree(w.b);
	return er;
}

/*
 * "tessronos.exec" of a file the POSIX programs mark executable or not
 * (chmod, objfs): XE_ON writes it from the first bytes of record 1 (h, n)
 * -- in place of the one there, else last in "tessronos" -- XE_OFF takes
 * it out with the comma that parts it from the member next to it, and
 * XE_AGAIN writes it anew only where it is, for bytes written again
 * (xf_refresh), so that a program written over keeps the mark and its
 * arch and abi follow the new bytes. Every other byte stays as it was.
 */
#define XE_ON		0
#define XE_OFF		1
#define XE_AGAIN	2
#define XF_EXEC_ROOM	256

LOCAL BOOL is_sp( UB c )
{
	return c == ' ' || c == 0x09 || c == 0x0a || c == 0x0d;
}

LOCAL ER exec_put( ID key, CONST UB *h, INT n, INT how )
{
	T_JSON	root, tf, ex;
	UB	*old = NULL;
	BUF	w;
	SZ	olen;
	INT	m, ks, ke, b;
	BOOL	has;
	ER	er = E_OK;

	m = knl_ob_atr_all(key, 0, &old, NULL);
	if ( m < 0 ) return (ER)m;
	olen = (SZ)m;
	if ( js_parse(old, (INT)olen, &root) < E_OK
	  || js_get(&root, "tessronos", &tf) < E_OK || js_type(&tf) != JS_OBJECT ) {
		if ( old != NULL ) Kfree(old);
		return ( how == XE_ON ) ? E_OBJ : E_OK;
	}
	has = ( js_get(&tf, "exec", &ex) >= E_OK );
	if ( !has && how != XE_ON ) {
		Kfree(old);
		return E_OK;
	}
	w.at = 0;
	w.max = (INT)olen + XF_EXEC_ROOM;
	w.b = (UB *)Kmalloc((SZ)w.max);
	if ( w.b == NULL ) {
		Kfree(old);
		return E_NOMEM;
	}
	if ( how == XE_OFF ) {
		/* from the key's opening quote: "exec" has no escape in it */
		ks = (INT)( ex.s - old );
		ke = ks + ex.len;
		while ( ks > 0 && old[ks] != ':' ) ks--;
		while ( ks > 0 && old[ks] != '"' ) ks--;
		if ( ks > 0 ) ks--;
		while ( ks > 0 && old[ks] != '"' ) ks--;
		for ( b = ks - 1; b > 0 && is_sp(old[b]); b-- ) ;
		if ( old[b] == ',' ) {
			ks = b;
		} else {
			for ( b = ke; b < (INT)olen && is_sp(old[b]); b++ ) ;
			if ( b < (INT)olen && old[b] == ',' ) ke = b + 1;
		}
		knl_memcpy(w.b, old, ks);
		w.at = ks;
		for ( b = ke; b < (INT)olen && w.at < w.max - 1; b++ ) w.b[w.at++] = old[b];
	} else if ( has ) {
		ks = (INT)( ex.s - old );
		knl_memcpy(w.b, old, ks);
		w.at = ks;
		put_exec(&w, h, n);
		for ( b = ks + ex.len; b < (INT)olen && w.at < w.max - 1; b++ ) w.b[w.at++] = old[b];
	} else {
		/* before the closing brace of "tessronos" */
		ke = (INT)( tf.s - old ) + tf.len - 1;
		knl_memcpy(w.b, old, ke);
		w.at = ke;
		for ( b = ke - 1; b > 0 && is_sp(old[b]); b-- ) ;
		if ( old[b] != '{' ) put(&w, ",");
		put(&w, "\"exec\":");
		put_exec(&w, h, n);
		for ( b = ke; b < (INT)olen && w.at < w.max - 1; b++ ) w.b[w.at++] = old[b];
	}
	er = ( w.at < w.max - 1 ) ? ob_set_atr(key, w.b, w.at) : E_LIMIT;
	Kfree(old);
	Kfree(w.b);
	return er;
}

/* An xmlTAD file: gathered whole, and made record 0 as it is */
LOCAL ER take_tad( CONST T_XFSRC *src, UB *first, INT nfirst, TS_UUID *p_uuid )
{
	UB	*all, *more;
	SZ	n = nfirst, cap = XF_TAD_FIRST, asz = 0;
	INT	got = 0, recno = -1;
	ID	key;
	ER	er;

	/* as long as the file is: the buffer twice as large each time it fills */
	if ( cap < (SZ)nfirst * 2 ) cap = (SZ)nfirst * 2;
	all = (UB *)Kmalloc(cap);
	if ( all == NULL ) {
		return E_NOMEM;
	}
	knl_memcpy(all, first, nfirst);
	for ( ;; ) {
		if ( n == cap ) {
			more = (UB *)Kmalloc(cap * 2);
			if ( more == NULL ) {
				Kfree(all);
				return E_NOMEM;
			}
			knl_memcpy(more, all, n);
			Kfree(all);
			all = more;
			cap *= 2;
		}
		got = src->read(src->ctx, all + n, cap - n);
		if ( got <= 0 ) break;
		n += got;
	}
	if ( got < 0 ) {
		Kfree(all);
		return (ER)got;
	}
	er = make_object(src, K_TAD, "application/x-xmltad", FALSE, NULL, 0, (UD)n, NULL, NULL, p_uuid);
	if ( er >= E_OK ) {
		key = ob_opn_obj(p_uuid, XF_OPS);
		er = ( key > 0 ) ? ob_apd_rec(key, OB_RT_TAD, 0, &recno) : (ER)key;
		if ( er >= E_OK ) er = ob_wri_rec(key, recno, 0, all, n, &asz);
		if ( key > 0 ) ob_cls_obj(key);
		if ( er < E_OK ) (void)ob_del_obj(p_uuid);
	}
	Kfree(all);
	return er;
}

/* Record 0 of a file kept in record 1: its lines, or its name */
LOCAL ER write_rec0( ID key, CONST T_XFSRC *src, UINT kind, CONST UB *text, INT ntext )
{
	BUF	w;
	SZ	asz = 0;
	INT	i, from;
	ER	er;

	w.max = XF_REC0_MAX;
	w.b = (UB *)Kmalloc(w.max);
	w.at = 0;
	if ( w.b == NULL ) {
		return E_NOMEM;
	}
	put(&w, "<tad version=\"1.0\" encoding=\"UTF-8\" filename=\"");
	put_xml(&w, src->filename, ext_at(src->filename));
	put(&w, "\"><document>");
	if ( kind == K_TEXT && text != NULL ) {
		for ( i = 0, from = 0; i <= ntext; i++ ) {
			if ( i == ntext || text[i] == '\n' ) {
				put(&w, "<p>");
				put_xml(&w, text + from, i - from);
				put(&w, "</p>");
				from = i + 1;
			}
		}
	} else {
		put(&w, "<p>");
		put_xml(&w, src->filename, slen(src->filename));
		put(&w, "</p>");
	}
	put(&w, "</document></tad>");
	er = ob_rpl_rec(key, 0, w.b, (SZ)w.at);	/* whole: a reader sees the old record or the new one */
	(void)asz;
	Kfree(w.b);
	return er;
}

EXPORT ER xf_import( CONST T_XFSRC *src, CONST TS_UUID *box, TS_UUID *p_uuid )
{
	UB		*buf, *text = NULL;
	CONST char	*type = NULL;
	UINT		kind;
	INT		got, ntext = 0, rec = -1;
	UD		total = 0;
	SZ		asz = 0;
	ID		key;
	ER		er;

	if ( src == NULL || src->filename == NULL || src->read == NULL || p_uuid == NULL ) {
		return E_PAR;
	}
	buf = (UB *)Kmalloc(XF_CHUNK);
	if ( buf == NULL ) {
		return E_NOMEM;
	}
	got = src->read(src->ctx, buf, XF_CHUNK);
	if ( got < 0 ) {
		Kfree(buf);
		return (ER)got;
	}
	kind = kind_of(src->filename, buf, got, &type);
	if ( kind == K_TAD ) {
		er = take_tad(src, buf, got, p_uuid);
		Kfree(buf);
		if ( er >= E_OK && box != NULL ) er = knl_obj_link_add(box, p_uuid);
		return er;
	}

	er = make_object(src, kind, type, TRUE, buf, got, 0, NULL, NULL, p_uuid);
	if ( er < E_OK ) {
		Kfree(buf);
		return er;
	}
	key = ob_opn_obj(p_uuid, XF_OPS);
	er = ( key > 0 ) ? ob_apd_rec(key, OB_RT_TAD, 0, &rec) : (ER)key;
	if ( er >= E_OK ) er = ob_apd_rec(key, kind_rt(kind), 0, &rec);
	if ( er >= E_OK && kind == K_TEXT ) {
		text = (UB *)Kmalloc(XF_TEXT_MAX);
	}
	/* the bytes, unchanged, into record 1 */
	while ( er >= E_OK && got > 0 ) {
		if ( text != NULL ) {
			INT	k = ( ntext + got <= XF_TEXT_MAX ) ? got : XF_TEXT_MAX - ntext;

			knl_memcpy(text + ntext, buf, k);
			ntext += k;
		}
		er = ob_wri_rec(key, 1, (D)total, buf, got, &asz);
		total += (UD)got;
		if ( er >= E_OK ) got = src->read(src->ctx, buf, XF_CHUNK);
		if ( got < 0 ) er = (ER)got;
	}
	if ( er >= E_OK ) {
		er = write_rec0(key, src, kind, text, ntext);
	}
	if ( er >= E_OK ) {
		er = meta_again(key, src, type, total);
	}
	if ( key > 0 ) ob_cls_obj(key);
	if ( text != NULL ) Kfree(text);
	Kfree(buf);
	if ( er < E_OK ) {
		(void)ob_del_obj(p_uuid);		/* nothing half taken in is kept */
		return er;
	}
	if ( box != NULL ) {
		er = knl_obj_link_add(box, p_uuid);
	}
	return er;
}

typedef struct {
	INT	fd;
} XFFD;

LOCAL INT fd_read( void *ctx, void *buf, SZ n )
{
	return fs_read(((XFFD *)ctx)->fd, buf, n);
}

EXPORT ER xf_import_path( CONST char *path, CONST char *source, CONST char *tessronos,
			  CONST T_OBPRT *prt, CONST TS_UUID *box, TS_UUID *p_uuid )
{
	T_XFSRC	src;
	T_FSTAT	st;
	XFFD	f;
	INT	i, base = 0;
	ER	er;

	if ( path == NULL ) {
		return E_PAR;
	}
	for ( i = 0; path[i] != 0; i++ ) {
		if ( path[i] == '/' ) base = i + 1;
	}
	f.fd = fs_open(path, O_RDONLY);
	if ( f.fd < 0 ) {
		return E_NOEXS;
	}
	knl_memset(&src, 0, sizeof(src));
	src.filename = (CONST UB *)path + base;
	src.source = source;
	src.mtime = ( fs_fstat(f.fd, &st) >= E_OK ) ? (D)st.mtime : 0;
	src.read = fd_read;
	src.ctx = &f;
	src.tessronos = tessronos;
	src.prt = prt;
	er = xf_import(&src, box, p_uuid);
	fs_close(f.fd);
	return er;
}

/* ---------------------------------------------------------------- a TADjs object */

/* A whole file of the file layer, in memory the caller frees; NULL when it is not there */
LOCAL UB *file_all( CONST char *path, SZ *p_size )
{
	T_FSTAT	st;
	UB	*b;
	INT	fd, n;
	SZ	at = 0;

	if ( fs_stat(path, &st) < EX_OK ) {
		return NULL;
	}
	b = (UB *)Kmalloc((SZ)st.size + 1);
	fd = ( b != NULL ) ? fs_open(path, O_RDONLY) : -1;
	if ( fd < 0 ) {
		if ( b != NULL ) Kfree(b);
		return NULL;
	}
	while ( at < (SZ)st.size && ( n = fs_read(fd, b + at, (SZ)st.size - at) ) > 0 ) {
		at += n;
	}
	fs_close(fd);
	b[at] = 0;
	*p_size = at;
	return b;
}

/* <dir>/<uuid><tail> */
LOCAL void tadjs_path( char *out, INT max, CONST char *dir, CONST char *us, CONST char *tail )
{
	BUF	w;

	w.b = (UB *)out;
	w.at = 0;
	w.max = max;
	put(&w, dir);
	put(&w, "/");
	put(&w, us);
	put(&w, tail);
}

/*
 * The metadata a TADjs object brings, with "tessronos.file" put in: into
 * its "tessronos" when it has one, as a new "tessronos" when it has none. The
 * rest is kept as it came.
 */
LOCAL INT tadjs_meta( CONST UB *j, INT len, CONST char *us, CONST char *source, UD size,
		       UB *out, INT max )
{
	T_JSON	root, tf;
	BUF	w, f;
	UB	*fb;
	INT	at, i, r;
	BOOL	has_tf, empty;

	if ( js_parse(j, len, &root) < E_OK || js_type(&root) != JS_OBJECT ) {
		return -1;
	}
	/* "tessronos.file": the fixed text, the identity, and the source escaped (six bytes a byte) */
	f.max = 512 + 6 * slen((CONST UB *)source);
	fb = (UB *)Kmalloc((SZ)f.max);
	if ( fb == NULL ) {
		return -1;
	}
	f.b = fb;
	f.at = 0;
	put(&f, "{\"name\":\"");
	put(&f, us);
	put(&f, "_0.xtad\",\"mediatype\":\"application/x-xmltad\",\"size\":");
	put_n(&f, size);
	put(&f, ",\"source\":\"");
	put_json(&f, (CONST UB *)source, slen((CONST UB *)source));
	put(&f, "\"}");

	has_tf = (BOOL)( js_get(&root, "tessronos", &tf) >= E_OK && js_type(&tf) == JS_OBJECT );
	if ( has_tf ) {
		at = (INT)( tf.s - j ) + 1;			/* just inside its '{' */
		for ( i = 1; i < tf.len - 1 && ( tf.s[i] == ' ' || tf.s[i] == '\n'
						|| tf.s[i] == '\r' || tf.s[i] == '\t' ); i++ ) ;
		empty = (BOOL)( tf.s[i] == '}' );
	} else {
		at = (INT)( root.s - j ) + root.len - 1;	/* at the root's '}' */
		for ( i = root.len - 2; i > 0 && ( root.s[i] == ' ' || root.s[i] == '\n'
						|| root.s[i] == '\r' || root.s[i] == '\t' ); i-- ) ;
		empty = (BOOL)( root.s[i] == '{' );
	}
	w.b = out;
	w.at = 0;
	w.max = max;
	if ( at >= max ) {
		Kfree(fb);
		return -1;
	}
	knl_memcpy(out, j, at);
	w.at = at;
	if ( has_tf ) {
		put(&w, "\"file\":");
		put(&w, (CONST char *)fb);
		if ( !empty ) put(&w, ",");
	} else {
		if ( !empty ) put(&w, ",");
		put(&w, "\"tessronos\":{\"file\":");
		put(&w, (CONST char *)fb);
		put(&w, "}");
	}
	Kfree(fb);
	for ( ; at < len && w.at < w.max - 1; at++ ) out[w.at++] = j[at];
	out[w.at] = 0;
	r = ( w.at < w.max - 1 ) ? w.at : -1;
	return r;
}

/* {uuid}.ico of a file set, read whole; NULL when there is none or it is no icon */
LOCAL UB *tadjs_icon( CONST char *dir, CONST char *us, SZ *p_len )
{
	char	path[FS_PATH_MAX];
	UB	*ico;

	*p_len = 0;
	tadjs_path(path, sizeof(path), dir, us, ".ico");
	ico = file_all(path, p_len);
	if ( ico != NULL && ( *p_len > OB_ICO_MAX || *p_len < 8
			      || !( ( ico[0] == 0 && ico[1] == 0 && ico[2] == 1 && ico[3] == 0 )
				 || ( ico[0] == 0x89 && ico[1] == 'P' && ico[2] == 'N' && ico[3] == 'G' ) ) ) ) {
		DLOG(WM, (UB *)"xf: the icon of %s is not an icon; left out\n", us);
		Kfree(ico);
		ico = NULL;
		*p_len = 0;
	}
	return ico;
}

EXPORT ER xf_import_tadjs( CONST char *dir, CONST TS_UUID *uuid, CONST char *source,
			   CONST T_OBPRT *prt, CONST TS_UUID *box )
{
	char	us[TS_UUID_STRLEN + 1], path[FS_PATH_MAX], tail[16];
	T_OBCRE	c;
	T_OBREF	r;
	T_FSTAT	st;
	TS_UUID	got;
	UB	*j, *meta, *rec;
	UD	size0;
	SZ	jl = 0, rl = 0;
	INT	ml, n;
	ER	er;

	if ( dir == NULL || uuid == NULL || ts_uuid_to_str(uuid, us, sizeof(us)) < E_OK ) {
		return E_PAR;
	}
	if ( ob_ref_obj(uuid, &r) >= E_OK ) {
		/* taken in before; its icon given now when it was taken in without one */
		er = E_OK;
		meta = knl_obj_icon(uuid, &rl);
		if ( meta != NULL ) {
			Kfree(meta);
		} else if ( ( rec = tadjs_icon(dir, us, &rl) ) != NULL ) {
			if ( knl_obj_icon_put(uuid, rec, rl) < E_OK ) {
				DLOG(WM, (UB *)"xf: the icon of %s could not be given\n", us);
			}
			Kfree(rec);
		}
		goto boxed;
	}
	tadjs_path(path, sizeof(path), dir, us, "_0.xtad");
	size0 = ( fs_stat(path, &st) >= EX_OK ) ? (UD)st.size : 0;
	tadjs_path(path, sizeof(path), dir, us, ".json");
	j = file_all(path, &jl);
	if ( j == NULL ) {
		return E_NOEXS;
	}
	/* the TADjs metadata, however long, and "tessronos.file" put in */
	{
		INT	room = (INT)jl + XF_META_FIXED + 6 * slen((CONST UB *)source);

		meta = (UB *)Kmalloc((SZ)room);
		ml = ( meta != NULL ) ? tadjs_meta(j, (INT)jl, us, ( source != NULL ) ? source : "",
						   size0, meta, room) : -1;
	}
	Kfree(j);
	if ( ml <= 0 ) {
		if ( meta != NULL ) Kfree(meta);
		return ( meta != NULL ) ? E_PAR : E_NOMEM;
	}
	knl_memset(&c, 0, sizeof(c));
	c.type = OB_T_STORAGE;
	c.sub = OB_S_FILE;
	c.json = meta;
	c.jsonsz = ml;
	c.prt = prt;
	c.uuid = *uuid;
	/* its icon, {uuid}.ico, made with it as its metadata is */
	rec = tadjs_icon(dir, us, &rl);
	c.icon = rec;
	c.iconsz = ( rec != NULL ) ? (SZ)rl : 0;
	er = ob_cre_obj(&c, &got);
	Kfree(meta);
	if ( rec != NULL ) {
		Kfree(rec);
	}

	/* its records, {uuid}_0.xtad, _1.xtad, ... as long as there are more */
	for ( n = 0; er >= E_OK; n++ ) {
		BUF	t;

		t.b = (UB *)tail;
		t.at = 0;
		t.max = sizeof(tail);
		put(&t, "_");
		put_n(&t, (UD)n);
		put(&t, ".xtad");
		tadjs_path(path, sizeof(path), dir, us, tail);
		rec = file_all(path, &rl);
		if ( rec == NULL ) break;
		er = knl_obj_record_put(uuid, n, OB_RT_TAD, 0, rec, rl);
		Kfree(rec);
	}
	if ( er < E_OK ) {
		(void)ob_del_obj(uuid);
		return er;
	}
    boxed:
	return ( box != NULL ) ? knl_obj_link_add(box, uuid) : E_OK;
}

/* ---------------------------------------------------------------- what was taken in */

/*
 * The file's name the object keeps in "tessronos.file.name", whole, in
 * memory of its own (Kfree it); NULL when it has none (or the memory
 * cannot be had).
 */
LOCAL UB *file_name( CONST TS_UUID *uuid )
{
	T_JSON	root, tf, f, nv;
	UB	*meta, *out = NULL;
	SZ	size = 0;

	meta = knl_obj_meta(uuid, &size);
	if ( meta == NULL ) {
		return NULL;
	}
	if ( js_parse(meta, (INT)size, &root) >= E_OK && js_get(&root, "tessronos", &tf) >= E_OK
	  && js_get(&tf, "file", &f) >= E_OK && js_get(&f, "name", &nv) >= E_OK
	  && js_type(&nv) == JS_STRING ) {
		/* unescaped, a string is never longer than its text */
		out = (UB *)Kmalloc((SZ)nv.len + 1);
		if ( out != NULL && js_str(&nv, out, nv.len + 1) <= 0 ) {
			Kfree(out);
			out = NULL;
		}
	}
	Kfree(meta);
	return out;
}

/*
 * The name an object goes out as, whole, in memory of its own (Kfree
 * it): the file's name it was taken in with, or its own name as xmlTAD.
 * NULL when it has neither or the memory cannot be had.
 */
LOCAL UB *name_dup( CONST TS_UUID *uuid )
{
	UB	*out = file_name(uuid), *own;
	SZ	len = 0;

	if ( out == NULL && ( own = knl_ob_name(uuid, &len, NULL) ) != NULL ) {
		out = (UB *)Kmalloc(len + 6);
		if ( out != NULL ) {
			knl_memcpy(out, own, (INT)len);
			knl_memcpy(out + len, ".xtad", 6);
		}
		Kfree(own);
	}
	return out;
}

EXPORT UB *xf_file_name_dup( CONST TS_UUID *uuid )
{
	return ( uuid != NULL ) ? file_name(uuid) : NULL;
}

EXPORT INT xf_data_rec( CONST TS_UUID *uuid )
{
	T_OBREF	r;

	if ( ob_ref_obj(uuid, &r) < E_OK ) {
		return E_NOEXS;
	}
	return ( r.nrec >= 2 ) ? 1 : 0;
}

/*
 * The name put in max bytes. One that does not fit keeps its extension
 * and loses the end of what is before it, at a whole letter; the whole
 * of it is name_dup's.
 */
EXPORT UB *xf_name_dup( CONST TS_UUID *uuid, SZ *p_len )
{
	UB	*full = ( uuid != NULL ) ? name_dup(uuid) : NULL;

	if ( p_len != NULL ) {
		*p_len = ( full != NULL ) ? (SZ)slen(full) : 0;
	}
	if ( full != NULL && full[0] == 0 ) {
		Kfree(full);
		full = NULL;
	}
	return full;
}

EXPORT ER xf_name( CONST TS_UUID *uuid, UB *name, INT max )
{
	UB	*full;
	INT	len, e, x, n;

	if ( name == NULL || max <= 0 ) {
		return E_PAR;
	}
	name[0] = 0;
	full = name_dup(uuid);
	if ( full == NULL ) {
		return E_NOEXS;
	}
	len = slen(full);
	if ( len <= max - 1 ) {
		knl_memcpy(name, full, len + 1);
		n = len;
	} else {
		e = ext_at(full);
		x = len - e;				/* the extension with its dot */
		if ( x >= max - 1 ) {
			x = 0;
			e = len;
		}
		n = (INT)knl_utf8_fit(full, e, (SZ)( max - 1 - x ));
		knl_memcpy(name, full, n);
		knl_memcpy(name + n, full + e, x);
		n += x;
		name[n] = 0;
	}
	Kfree(full);
	return ( n > 0 ) ? E_OK : E_NOEXS;
}

EXPORT ER xf_find( CONST TS_UUID *box, CONST UB *filename, TS_UUID *p_uuid )
{
	TS_UUID	*ids;
	UB	*name;
	INT	n = 0, i, all;
	ER	er = E_NOEXS;

	if ( box == NULL || filename == NULL || p_uuid == NULL ) {
		return E_PAR;
	}
	/* every link of the box, however many: asked how many, then taken */
	if ( ob_lst_lnk(box, NULL, NULL, 0, &n) < E_OK || n <= 0 ) {
		return E_NOEXS;
	}
	all = n;
	ids = (TS_UUID *)Kmalloc(sizeof(TS_UUID) * (SZ)all);
	if ( ids != NULL && ob_lst_lnk(box, NULL, ids, all, &n) >= E_OK ) {
		for ( i = 0; i < n && i < all && er < E_OK; i++ ) {
			name = name_dup(&ids[i]);
			if ( name != NULL && name[0] != 0 && same_nocase(name, filename) ) {
				*p_uuid = ids[i];
				er = E_OK;
			}
			if ( name != NULL ) Kfree(name);
		}
	}
	if ( ids != NULL ) Kfree(ids);
	return er;
}

LOCAL ER rename_file( CONST TS_UUID *uuid, CONST UB *filename, BOOL sys )
{
	T_JSON	root, tf, f, nv;
	UB	*old, *stem;
	BUF	w;
	SZ	olen = 0;
	INT	e, at, n;
	ID	key;
	ER	er;

	if ( uuid == NULL || filename == NULL || filename[0] == 0 ) {
		return E_PAR;
	}
	/*
	 * The object is named by the file's name without its extension,
	 * whole: the stem is copied into room of its own length, so a long
	 * name is never cut (in the middle of a letter or anywhere else).
	 */
	e = ext_at(filename);
	if ( e > 0 ) {
		stem = (UB *)Kmalloc((SZ)e + 1);
		if ( stem == NULL ) {
			return E_NOMEM;
		}
		knl_memcpy(stem, filename, e);
		stem[e] = 0;
		er = sys ? knl_obj_rename_sys(uuid, stem) : knl_obj_rename(uuid, stem);
		Kfree(stem);
	} else {
		er = sys ? knl_obj_rename_sys(uuid, filename) : knl_obj_rename(uuid, filename);
	}
	if ( er < E_OK ) {
		return er;
	}

	/* "tessronos.file.name", when it was taken in from a file */
	key = 0;
	old = NULL;
	if ( sys ) {
		n = knl_ob_meta_all(uuid, 0, &old, NULL);	/* the object's protection not asked */
	} else {
		key = ob_opn_obj(uuid, OB_OP_ATRRD | OB_OP_ATRWR | OB_O_WEXCL);	/* read, changed, written back */
		if ( key <= 0 ) {
			return (ER)key;
		}
		n = knl_ob_atr_all(key, 0, &old, NULL);
	}
	olen = ( n > 0 ) ? (SZ)n : 0;
	w.at = 0;
	w.max = (INT)olen + XF_META_FIXED + 6 * slen(filename);
	w.b = ( n >= 0 ) ? (UB *)Kmalloc((SZ)w.max) : NULL;
	er = ( n < 0 ) ? (ER)n : ( w.b == NULL ) ? E_NOMEM : E_OK;
	if ( er >= E_OK && js_parse(old, (INT)olen, &root) >= E_OK
	  && js_get(&root, "tessronos", &tf) >= E_OK && js_get(&tf, "file", &f) >= E_OK
	  && js_get(&f, "name", &nv) >= E_OK ) {
		at = (INT)( nv.s - old );
		knl_memcpy(w.b, old, at);
		w.at = at;
		put(&w, "\"");
		put_json(&w, filename, slen(filename));
		put(&w, "\"");
		for ( at += nv.len; at < (INT)olen && w.at < w.max - 1; at++ ) w.b[w.at++] = old[at];
		er = ( w.at >= w.max - 1 ) ? E_LIMIT : sys ? knl_obj_meta_put_sys(uuid, w.b, w.at) : ob_set_atr(key, w.b, w.at);
	}
	if ( key > 0 ) ob_cls_obj(key);
	if ( old != NULL ) Kfree(old);
	if ( w.b != NULL ) Kfree(w.b);
	return er;
}

/* The object's name and "tessronos.file.name" changed as one change of the file (refresh_as) */
EXPORT ER xf_rename( CONST TS_UUID *uuid, CONST UB *filename )
{
	ER	er;

	if ( uuid == NULL || filename == NULL || filename[0] == 0 ) {
		return E_PAR;
	}
	er = knl_obj_lock(uuid);
	if ( er < E_OK ) {
		return er;
	}
	er = rename_file(uuid, filename, FALSE);
	knl_obj_unlock(uuid);
	return er;
}

/*
 * xf_rename with the system's right: the POSIX layer's rename and unlink
 * ask the right of the box (a directory's w, as Linux does), not the
 * file's own, so a read-only file is renamed as on Linux
 */
EXPORT ER xf_rename_sys( CONST TS_UUID *uuid, CONST UB *filename )
{
	ER	er;

	if ( uuid == NULL || filename == NULL || filename[0] == 0 ) {
		return E_PAR;
	}
	er = knl_obj_lock(uuid);
	if ( er < E_OK ) {
		return er;
	}
	er = rename_file(uuid, filename, TRUE);
	knl_obj_unlock(uuid);
	return er;
}

/* ---------------------------------------------------------------- giving out */

EXPORT ER xf_export( CONST TS_UUID *uuid, XF_WRITE write, void *ctx, UB **p_name, SZ *p_len )
{
	UB	*buf, *name = NULL;
	SZ	asz = 0, nl = 0;
	D	at = 0;
	INT	rec;
	ID	key;
	ER	er;

	if ( p_name != NULL ) *p_name = NULL;
	if ( p_len != NULL ) *p_len = 0;
	if ( uuid == NULL || write == NULL ) {
		return E_PAR;
	}
	rec = xf_data_rec(uuid);
	if ( rec < 0 ) {
		return (ER)rec;
	}
	if ( p_name != NULL ) {
		name = xf_name_dup(uuid, &nl);
		if ( name == NULL ) {
			return E_NOEXS;
		}
	}
	key = ob_opn_obj(uuid, OB_OP_R);
	if ( key <= 0 ) {
		if ( name != NULL ) Kfree(name);
		return (ER)key;
	}
	buf = (UB *)Kmalloc(XF_CHUNK);
	er = ( buf != NULL ) ? E_OK : E_NOMEM;
	while ( er >= E_OK ) {
		er = ob_rea_rec(key, rec, at, buf, XF_CHUNK, &asz);
		if ( er < E_OK || asz <= 0 ) break;
		if ( write(ctx, buf, asz) < 0 ) {
			er = E_IO;
			break;
		}
		at += asz;
		if ( asz < XF_CHUNK ) break;
	}
	if ( er == E_NOEXS && at > 0 ) er = E_OK;	/* read past the end */
	if ( buf != NULL ) Kfree(buf);
	ob_cls_obj(key);
	if ( er < E_OK ) {
		if ( name != NULL ) Kfree(name);
		return er;
	}
	if ( p_name != NULL ) {
		*p_name = name;
		if ( p_len != NULL ) *p_len = nl;
	}
	return E_OK;
}

/* ---------------------------------------------------------------- made and written as a file */

LOCAL INT read_none( void *ctx, void *buf, SZ n )
{
	(void)ctx; (void)buf; (void)n;
	return 0;
}

/*
 * "tessronos.posixMade" of an object the POSIX layer made (objfs: open
 * with O_CREAT, symlink, mkdir): one whose last name a POSIX program
 * takes away is deleted, as unlink(2) deletes a file, where any other
 * object stays a 屑実身 (design 7.2)
 */
#define XF_POSIX_MADE	"\"posixMade\":true"

LOCAL ER create_as( CONST UB *filename, CONST TS_UUID *box, CONST char *members, TS_UUID *p_uuid )
{
	T_XFSRC		src;
	CONST char	*type = NULL;
	UINT		kind;
	INT		rec = -1;
	ID		key;
	ER		er;

	if ( filename == NULL || filename[0] == 0 || p_uuid == NULL ) {
		return E_PAR;
	}
	knl_memset(&src, 0, sizeof(src));
	src.filename = filename;
	src.source = "posix";
	src.read = read_none;
	src.tessronos = members;
	(void)dt_gettime(&src.mtime);
	kind = kind_of(filename, NULL, 0, &type);
	if ( kind == K_TAD || kind == K_ELF || kind == K_FONT || kind == K_IMAGE ) {
		kind = K_BINARY;		/* nothing in it yet: what it is comes with its bytes */
		type = "application/octet-stream";
	}
	er = make_object(&src, kind, type, TRUE, NULL, 0, 0, box, NULL, p_uuid);
	if ( er < E_OK ) {
		return er;
	}
	key = ob_opn_obj(p_uuid, XF_OPS);
	er = ( key > 0 ) ? ob_apd_rec(key, OB_RT_TAD, 0, &rec) : (ER)key;
	if ( er >= E_OK ) er = ob_apd_rec(key, kind_rt(kind), 0, &rec);
	if ( er >= E_OK ) er = write_rec0(key, &src, kind, (CONST UB *)"", 0);
	if ( key > 0 ) ob_cls_obj(key);
	if ( er >= E_OK && box != NULL ) {
		er = knl_obj_link_add(box, p_uuid);
	}
	if ( er < E_OK ) {
		(void)ob_del_obj(p_uuid);
	}
	return er;
}

EXPORT ER xf_create( CONST UB *filename, CONST TS_UUID *box, TS_UUID *p_uuid )
{
	return create_as(filename, box, NULL, p_uuid);
}

EXPORT ER xf_create_posix( CONST UB *filename, CONST TS_UUID *box, TS_UUID *p_uuid )
{
	return create_as(filename, box, XF_POSIX_MADE, p_uuid);
}

/*
 * A FIFO (mkfifo, design 7.2, FIFOs): a file of no bytes the POSIX layer
 * made, marked "tessronos.fifo"; objfs opens it as a pipe shared by those
 * who open it
 */
EXPORT ER xf_mkfifo( CONST UB *filename, CONST TS_UUID *box, TS_UUID *p_uuid )
{
	return create_as(filename, box, XF_POSIX_MADE ",\"fifo\":true", p_uuid);
}

/*
 * A symbolic link (design 7.2): an object of the file's form whose
 * metadata names where it leads ("tessronos.file.link"); record 1 holds
 * the same text and record 0 shows it, so that it opens in the text
 * editor as one line, not to be edited.
 */
EXPORT ER xf_symlink( CONST UB *filename, CONST UB *target, CONST TS_UUID *box, TS_UUID *p_uuid )
{
	T_XFSRC		src;
	INT		rec = -1, tl;
	ID		key;
	ER		er;

	if ( filename == NULL || filename[0] == 0 || target == NULL || target[0] == 0 || p_uuid == NULL ) {
		return E_PAR;
	}
	tl = slen(target);
	knl_memset(&src, 0, sizeof(src));
	src.filename = filename;
	src.source = "posix";
	src.read = read_none;
	src.tessronos = XF_POSIX_MADE;		/* only the POSIX layer makes one */
	(void)dt_gettime(&src.mtime);
	er = make_object(&src, K_TEXT, "inode/symlink", TRUE, NULL, 0, (UD)tl, box, target, p_uuid);
	if ( er < E_OK ) {
		return er;
	}
	key = ob_opn_obj(p_uuid, XF_OPS);
	er = ( key > 0 ) ? ob_apd_rec(key, OB_RT_TAD, 0, &rec) : (ER)key;
	if ( er >= E_OK ) er = ob_apd_rec(key, kind_rt(K_TEXT), 0, &rec);
	if ( er >= E_OK ) er = ob_rpl_rec(key, 1, target, (SZ)tl);
	if ( er >= E_OK ) er = write_rec0(key, &src, K_TEXT, target, tl);
	if ( key > 0 ) ob_cls_obj(key);
	if ( er >= E_OK && box != NULL ) {
		er = knl_obj_link_add(box, p_uuid);
	}
	if ( er < E_OK ) {
		(void)ob_del_obj(p_uuid);
	}
	return er;
}

/*
 * Record 0 and "tessronos.file" made again from record 1, as a file of
 * this name (name: Kmalloc, freed here). The caller holds the file's
 * lock (knl_obj_lock): two closings at once, or a closing and a chmod,
 * a rename or a write, wait for each other instead of the second key
 * that keeps writers out being refused (E_BUSY), and each makes them
 * from record 1 as it is when its turn comes.
 */
LOCAL ER refresh_as( CONST TS_UUID *uuid, UB *name )
{
	T_XFSRC		src;
	T_OBREC		recs[4];
	UB		*text;
	CONST char	*type = NULL;
	UINT		kind;
	SZ		asz = 0;
	UD		size = 0;
	INT		cnt = 0, i;
	ID		key;
	ER		er;

	/* a file the POSIX programs wrote: its record 0 and metadata made again, others still reading it */
	key = ob_opn_obj(uuid, ( XF_OPS & ~OB_O_EXCL ) | OB_O_WEXCL);
	if ( key <= 0 ) {
		Kfree(name);
		return (ER)key;
	}
	er = ob_lst_rec(key, recs, 4, &cnt);
	for ( i = 0; er >= E_OK && i < cnt && i < 4; i++ ) {
		if ( recs[i].recno == 1 ) size = recs[i].size;
	}
	text = (UB *)Kmalloc(XF_TEXT_MAX);
	if ( er >= E_OK && text == NULL ) er = E_NOMEM;
	if ( er >= E_OK ) {
		er = ob_rea_rec(key, 1, 0, text, XF_TEXT_MAX, &asz);
		if ( er == E_NOEXS ) { er = E_OK; asz = 0; }
	}
	if ( er >= E_OK ) {
		knl_memset(&src, 0, sizeof(src));
		src.filename = name;
		src.source = "posix";
		(void)dt_gettime(&src.mtime);
		kind = kind_of(name, text, (INT)asz, &type);
		if ( kind == K_TAD ) {
			kind = K_TEXT;			/* it stays in record 1 as it is */
		}
		er = write_rec0(key, &src, kind, text, (INT)asz);
		if ( er >= E_OK ) er = meta_again(key, &src, type, size);
		if ( er >= E_OK ) er = exec_put(key, text, (INT)asz, XE_AGAIN);
	}
	if ( text != NULL ) Kfree(text);
	Kfree(name);
	ob_cls_obj(key);
	return er;
}

EXPORT ER xf_refresh( CONST TS_UUID *uuid )
{
	UB	*name = ( uuid != NULL ) ? file_name(uuid) : NULL;
	ER	er;

	if ( name == NULL || name[0] == 0 ) {
		if ( name != NULL ) Kfree(name);
		return E_PAR;			/* not one of the file's form */
	}
	er = knl_obj_lock(uuid);
	if ( er < E_OK ) {
		Kfree(name);
		return er;
	}
	er = refresh_as(uuid, name);
	knl_obj_unlock(uuid);
	return er;
}

/* Head bytes of record 1 enough for the program headers and the brand note */
#define XF_EXEC_HEAD	4096

/*
 * Whether the metadata marks the file executable ("tessronos.exec"),
 * read through a key of the attributes alone, which keeps out nobody
 */
LOCAL BOOL exec_marked( CONST TS_UUID *uuid )
{
	T_JSON	root, tf, ex;
	UB	*old = NULL;
	BOOL	has = FALSE;
	INT	m;
	ID	key;

	key = ob_opn_obj(uuid, OB_OP_ATRRD);
	if ( key <= 0 ) {
		return FALSE;
	}
	m = knl_ob_atr_all(key, 0, &old, NULL);
	ob_cls_obj(key);
	if ( m > 0 && js_parse(old, m, &root) >= E_OK && js_get(&root, "tessronos", &tf) >= E_OK
	  && js_type(&tf) == JS_OBJECT && js_get(&tf, "exec", &ex) >= E_OK ) {
		has = TRUE;
	}
	if ( old != NULL ) Kfree(old);
	return has;
}

EXPORT ER xf_exec( CONST TS_UUID *uuid, BOOL on )
{
	UB	*head;
	SZ	asz = 0;
	ID	key;
	ER	er;

	if ( uuid == NULL ) {
		return E_PAR;
	}
	head = (UB *)Kmalloc(XF_EXEC_HEAD);
	if ( head == NULL ) {
		return E_NOMEM;
	}
	/* the metadata read and written back under the file's lock (refresh_as) */
	er = knl_obj_lock(uuid);
	if ( er < E_OK ) {
		Kfree(head);
		return er;
	}
	if ( exec_marked(uuid) == on ) {
		/* so already: nothing written, and no key keeping writers out opened */
		knl_obj_unlock(uuid);
		Kfree(head);
		return E_OK;
	}
	key = ob_opn_obj(uuid, ( XF_OPS & ~OB_O_EXCL ) | OB_O_WEXCL);
	er = ( key > 0 ) ? E_OK : (ER)key;
	if ( er >= E_OK && on ) {
		er = ob_rea_rec(key, 1, 0, head, XF_EXEC_HEAD, &asz);
		if ( er == E_NOEXS ) { er = E_OK; asz = 0; }
	}
	if ( er >= E_OK ) {
		er = exec_put(key, head, (INT)asz, on ? XE_ON : XE_OFF);
	}
	if ( key > 0 ) ob_cls_obj(key);
	knl_obj_unlock(uuid);
	Kfree(head);
	return er;
}

EXPORT ER xf_refile( CONST TS_UUID *uuid, CONST UB *filename )
{
	UB	*stem, *name;
	INT	e, n;
	ER	er;

	if ( uuid == NULL || filename == NULL || filename[0] == 0 ) {
		return E_PAR;
	}
	n = slen(filename);
	e = ext_at(filename);
	stem = (UB *)Kmalloc((SZ)( ( e > 0 ) ? e : n ) + 1);
	name = (UB *)Kmalloc((SZ)n + 1);
	if ( stem == NULL || name == NULL ) {
		if ( stem != NULL ) Kfree(stem);
		if ( name != NULL ) Kfree(name);
		return E_NOMEM;
	}
	knl_memcpy(stem, filename, ( e > 0 ) ? e : n);
	stem[( e > 0 ) ? e : n] = 0;
	knl_memcpy(name, filename, n + 1);
	/* renamed and made again as one change of the file (refresh_as) */
	er = knl_obj_lock(uuid);
	if ( er < E_OK ) {
		Kfree(stem);
		Kfree(name);
		return er;
	}
	er = knl_obj_rename(uuid, stem);
	Kfree(stem);
	if ( er < E_OK ) {
		Kfree(name);
	} else {
		er = refresh_as(uuid, name);
	}
	knl_obj_unlock(uuid);
	return er;
}
