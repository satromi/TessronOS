/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	fc_conv.c
 *	文字種の変換 (fc.h): the letters of an element's xmlTAD changed, and
 *	the changes asked of the program that edits the content.
 *
 *	The element is read from the content object and the whole element,
 *	changed, is asked for with SHC_Q_REPLACE: the program does it as its
 *	own operation, so 取消 takes it back. Each request is checked against
 *	the element alone (SHC_QF_ELEM), so the person typing in another
 *	paragraph meanwhile does not refuse it; an element that was changed
 *	is read again and asked again, a few times at most.
 *
 *	The characters are counted as the header's selfrom and selto count
 *	them: what is between the element's tags, an entity as the one it
 *	stands for, each UTF-8 sequence as one, newlines counted.
 *
 *	In a sheet the elements are its cells, each a piece as the sheet
 *	writes it (<calcPos/> and the words after it), and a cell is changed
 *	whole: a sheet selects cells, not characters within one.
 *
 *	A link among the letters is one character, as the header counts it.
 *	The change leaves it as it is (the program takes a paragraph whose
 *	links are written as they were); counting counts the letters of the
 *	name it shows. The real objects the links alone selected point at
 *	are changed through the keys the desktop gave: through the queue of
 *	the window that shows one, or by its record 0 written anew.
 */

#include <ts/tvport.h>
#include "fc.h"

#define FC_TRIES	4		/* an element changed meanwhile read again at most */
#define FC_IDS		64		/* elements selected looked for at first */
#define FC_WAIT_MS	10000		/* the program's answer to one request */

/* The kernel's Kfree does not take NULL, as free does */
#define FREE(p)		do { void *free_p_ = (void *)(p); if ( free_p_ != NULL ) Kfree(free_p_); } while (0)

/* Bytes of the character of text at s[i] (len bytes in all): an entity, a UTF-8 sequence */
LOCAL SZ char_len( CONST UB *s, SZ i, SZ len )
{
	SZ	n = 1, k;

	if ( s[i] == '&' ) {
		for ( k = i + 1; k < len && k < i + 12; k++ ) {
			if ( s[k] == ';' ) return k - i + 1;
			if ( s[k] == '<' || s[k] == '&' ) break;
		}
		return 1;
	}
	if ( s[i] >= 0xF0 ) n = 4;
	else if ( s[i] >= 0xE0 ) n = 3;
	else if ( s[i] >= 0xC0 ) n = 2;
	if ( i + n > len ) n = len - i;
	return n;
}

/* Past the tag at s[i] ('<'), its quoted values with '>' in them read over */
LOCAL SZ past_tag( CONST UB *s, SZ i, SZ len )
{
	UB	q = 0;

	for ( i++; i < len; i++ ) {
		if ( q != 0 ) {
			if ( s[i] == q ) q = 0;
		} else if ( s[i] == '"' || s[i] == '\'' ) {
			q = s[i];
		} else if ( s[i] == '>' ) {
			return i + 1;
		}
	}
	return len;
}

/* The half-width letter of the full-width one at s[i] (3 bytes), 0 not one */
LOCAL UB half_of( CONST UB *s, SZ i, SZ len )
{
	if ( i + 3 > len || s[i] != 0xEF ) {
		return 0;
	}
	if ( s[i + 1] == 0xBC ) {
		if ( s[i + 2] >= 0x90 && s[i + 2] <= 0x99 ) return (UB)( '0' + ( s[i + 2] - 0x90 ) );	/* U+FF10-FF19 */
		if ( s[i + 2] >= 0xA1 && s[i + 2] <= 0xBA ) return (UB)( 'A' + ( s[i + 2] - 0xA1 ) );	/* U+FF21-FF3A */
	} else if ( s[i + 1] == 0xBD ) {
		if ( s[i + 2] >= 0x81 && s[i + 2] <= 0x9A ) return (UB)( 'a' + ( s[i + 2] - 0x81 ) );	/* U+FF41-FF5A */
	}
	return 0;
}

EXPORT INT fc_zen2han( CONST UB *in, SZ len, UW from, UW to, UB *out, SZ *p_olen )
{
	SZ	i = 0, o = 0, n;
	UW	at = 0;
	INT	changed = 0;
	UB	h;

	while ( i < len ) {
		if ( in[i] == '<' ) {
			/* a link is one character, left whole; any other tag counts nothing */
			SZ	ln = tf_link_len(in + i, len - i);

			n = ( ln > 0 ) ? ln : past_tag(in, i, len) - i;
			knl_memcpy(out + o, in + i, (INT)n);
			o += n;
			i += n;
			if ( ln > 0 ) at++;
			continue;
		}
		n = char_len(in, i, len);
		h = ( at >= from && ( to == 0 || at < to ) ) ? half_of(in, i, len) : 0;
		if ( h != 0 && n == 3 ) {
			out[o++] = h;
			changed++;
		} else {
			knl_memcpy(out + o, in + i, (INT)n);
			o += n;
		}
		i += n;
		at++;
	}
	*p_olen = o;
	return changed;
}

EXPORT INT fc_count( CONST UB *in, SZ len )
{
	return tf_chars(in, len, 0, 0, TF_C_NAMES, NULL, NULL);
}

/* The elements selected (every: all of them), in order, into *p_ids (made as large as it must be): how many, or an error */
LOCAL INT selected( T_SHCRD *rd, BOOL every, UW **p_ids, INT *p_cap )
{
	INT	n;

	for ( ;; ) {
		if ( *p_ids == NULL ) {
			*p_cap = FC_IDS;
			*p_ids = (UW *)Kmalloc(sizeof(UW) * FC_IDS);
			if ( *p_ids == NULL ) return E_NOMEM;
		}
		n = shc_find(rd, ( every ? SHC_A_EVERY : SHC_A_SELECT ) | SHC_A_BACK, NULL, *p_ids, *p_cap);
		if ( n <= *p_cap ) return n;
		FREE(*p_ids);
		*p_ids = (UW *)Kmalloc(sizeof(UW) * (SZ)n);
		if ( *p_ids == NULL ) return E_NOMEM;
		*p_cap = n;
		/* found again into the larger room: the content may have moved on meanwhile */
	}
}

/* An element's xmlTAD into *p_buf (made as large as it must be): E_OK and *p_len */
LOCAL ER text_of( T_SHCRD *rd, UW id, UB **p_buf, SZ *p_cap, SZ *p_len )
{
	SZ	need = 0;
	ER	er;

	er = shc_text(rd, id, NULL, 0, &need);
	if ( er < E_OK ) return er;
	if ( need > *p_cap || *p_buf == NULL ) {
		FREE(*p_buf);
		*p_cap = need + 1;
		*p_buf = (UB *)Kmalloc(*p_cap * 2);
		if ( *p_buf == NULL ) return E_NOMEM;
	}
	er = shc_text(rd, id, *p_buf, *p_cap, p_len);
	return ( er == E_NOMEM ) ? E_CTX : er;	/* grown meanwhile: read again */
}

LOCAL ER convert( T_SHCRD *rd, T_SHCRQ *rq, BOOL every, FC_STEP step, void *arg, INT *p_changed )
{
	UW		*ids = NULL, serial, selfrom, selto;
	UB		*buf = NULL, *out;
	SZ		cap = 0, len = 0, olen = 0;
	INT		icap = 0, n, i, ch, tries = 0;
	UINT		kind;
	T_SHCANS	ans;
	ER		er = E_OK;

	if ( p_changed != NULL ) *p_changed = 0;
	if ( rd == NULL ) {
		return E_PAR;
	}
again:
	er = shc_snap(rd);
	if ( er < E_OK ) goto done;
	{
		CONST T_SHCHEAD	*h = shc_head(rd);

		if ( h == NULL || ( h->kind != SHC_C_DOC && h->kind != SHC_C_CALC ) ) {
			er = E_NOSPT;
			goto done;
		}
		kind = h->kind;
		if ( rq == NULL ) {
			er = E_NOSPT;		/* the program takes no requests */
			goto done;
		}
		serial = h->serial;
		selfrom = every ? 0 : h->selfrom;
		selto = every ? 0 : h->selto;
	}
	n = selected(rd, every, &ids, &icap);
	if ( n < 0 ) {
		er = (ER)n;
		goto done;
	}
	if ( n == 0 && !every ) {
		er = E_OBJ;
		goto done;
	}
	for ( i = 0; i < n; i++ ) {
		UW	from = ( i == 0 ) ? selfrom : 0;
		UW	to = ( i == n - 1 ) ? selto : 0;

		if ( step != NULL && !step(arg, i, n) ) {
			er = E_ABORT;
			goto done;
		}
		if ( every && kind == SHC_C_DOC ) {
			/* the paragraphs alone: the settings hold no letters to change */
			CONST T_SHCELEM	*e = shc_elem(rd, ids[i]);

			if ( e == NULL || e->kind != SHC_K_TEXT ) continue;
		}
		if ( kind == SHC_C_CALC ) {
			/*
			 * A sheet takes the replacement of a cell alone (its <calcPos/> and
			 * what follows): a chart selected is passed over. Its header has
			 * no characters selected within a cell, so the whole cell is changed.
			 */
			CONST T_SHCELEM	*e = shc_elem(rd, ids[i]);

			if ( e == NULL || e->kind != SHC_K_CELL ) continue;
			from = to = 0;
		}
		er = text_of(rd, ids[i], &buf, &cap, &len);
		if ( er == E_NOEXS ) continue;		/* gone since it was found */
		if ( er == E_CTX ) break;
		if ( er < E_OK ) goto done;
		out = buf + cap;			/* the room after what was read: never longer */
		ch = fc_zen2han(buf, len, from, to, out, &olen);
		if ( ch == 0 ) continue;
		er = shc_req_do(rq, SHC_Q_REPLACE, SHC_QF_ELEM, serial, ids[i], 0, out, olen, &ans, FC_WAIT_MS);
		if ( er == E_CTX ) break;
		if ( er == E_NOSPT || er == E_OBJ ) {
			er = E_OK;
			continue;		/* not taken there (a cell with a link, one protected): the others go on */
		}
		if ( er < E_OK ) goto done;
		if ( p_changed != NULL ) *p_changed += ch;
	}
	if ( er == E_CTX ) {
		/* changed since it was read: read again; what was changed has nothing more to change */
		if ( ++tries < FC_TRIES ) goto again;
		goto done;
	}
	er = E_OK;
	if ( step != NULL ) (void)step(arg, n, n);
done:
	FREE(ids);
	FREE(buf);
	return er;
}

EXPORT ER fc_convert( T_SHCRD *rd, T_SHCRQ *rq, FC_STEP step, void *arg, INT *p_changed )
{
	return convert(rd, rq, FALSE, step, arg, p_changed);
}

EXPORT ER fc_convert_all( T_SHCRD *rd, T_SHCRQ *rq, FC_STEP step, void *arg, INT *p_changed )
{
	return convert(rd, rq, TRUE, step, arg, p_changed);
}

EXPORT INT fc_count_sel( T_SHCRD *rd )
{
	CONST T_SHCHEAD	*h;
	UW		*ids = NULL, from, to;
	UB		*buf = NULL;
	SZ		cap = 0, len = 0;
	INT		icap = 0, n, i, total = 0;
	BOOL		doc;
	ER		er;

	er = shc_snap(rd);
	if ( er < E_OK && er != E_NOEXS ) return er;
	h = shc_head(rd);
	if ( h == NULL ) return E_NOEXS;
	doc = (BOOL)( h->kind == SHC_C_DOC );
	from = doc ? h->selfrom : 0;
	to = doc ? h->selto : 0;
	n = selected(rd, FALSE, &ids, &icap);
	for ( i = 0; i < n; i++ ) {
		er = text_of(rd, ids[i], &buf, &cap, &len);
		if ( er < E_OK ) continue;		/* gone, or grown since: counted as it is */
		total += tf_chars(buf, len, ( i == 0 ) ? from : 0, ( i == n - 1 ) ? to : 0, TF_C_NAMES, NULL, NULL);
	}
	FREE(ids);
	FREE(buf);
	return ( n < 0 ) ? n : total;
}

EXPORT INT fc_count_obj( TV_FUNC *f, INT i )
{
	UB	*buf = NULL;
	SZ	len = 0;
	INT	n;
	ER	er;

	er = tf_obj_read(f, i, &buf, &len);
	if ( er < E_OK ) return er;
	n = fc_count(buf, len);
	Kfree(buf);
	return n;
}

EXPORT ER fc_convert_objs( TV_FUNC *f, FC_STEP step, void *arg, INT *p_changed, INT *changed )
{
	TV_FNOBJ	*o;
	UB		*buf, *out;
	SZ		len, olen;
	INT		i, ch, all = 0;
	ER		er, first = E_OK;

	if ( p_changed != NULL ) *p_changed = 0;
	if ( f == NULL || f->obj == NULL || f->nobj <= 0 ) {
		return E_OBJ;
	}
	for ( i = 0; i < f->nobj; i++ ) {
		o = &f->obj[i];
		if ( changed != NULL ) changed[i] = -1;
		if ( step != NULL && !step(arg, i, f->nobj) ) {
			return E_ABORT;
		}
		if ( o->kind != SHC_C_DOC && o->kind != SHC_C_CALC ) {
			continue;		/* a figure: no letters of its own to change */
		}
		ch = 0;
		if ( o->rd != NULL ) {
			/* a window shows it: asked of its program, which 取消 takes back */
			er = ( o->rq != NULL ) ? fc_convert_all(o->rd, o->rq, NULL, NULL, &ch) : E_NOSPT;
		} else {
			buf = NULL;
			len = 0;
			er = tf_obj_read(f, i, &buf, &len);
			if ( er >= E_OK ) {
				out = (UB *)Kmalloc(len + 1);
				if ( out == NULL ) {
					er = E_NOMEM;
				} else {
					olen = 0;
					ch = fc_zen2han(buf, len, 0, 0, out, &olen);
					if ( ch > 0 ) er = tf_obj_write(f, i, out, olen);
					Kfree(out);
				}
				Kfree(buf);
			}
		}
		if ( er < E_OK ) {
			if ( first >= E_OK ) first = er;
			continue;
		}
		if ( changed != NULL ) changed[i] = ch;
		all += ch;
	}
	if ( step != NULL ) (void)step(arg, f->nobj, f->nobj);
	if ( p_changed != NULL ) *p_changed = all;
	return first;
}

EXPORT INT fc_count_all( T_SHCRD *rd )
{
	UB	*buf;
	SZ	need = 0, got = 0;
	INT	n;
	ER	er;

	er = shc_snap(rd);
	if ( er < E_OK && er != E_NOEXS ) return er;
	er = shc_text(rd, 0, NULL, 0, &need);
	if ( er < E_OK ) return er;
	buf = (UB *)Kmalloc(need + 1);
	if ( buf == NULL ) return E_NOMEM;
	er = shc_text(rd, 0, buf, need + 1, &got);
	n = ( er >= E_OK ) ? fc_count(buf, got) : (INT)er;
	Kfree(buf);
	return n;
}
