/*
 *----------------------------------------------------------------------
 *    TessronOS
 *
 *    Copyright (C) 2026 satromi
 *    This software is distributed under the T-License 2.2.
 *----------------------------------------------------------------------
 */

/*
 *	lxp_main.c
 *	The command lxpkg: Linux programs of Alpine Linux, got by the
 *	person who runs it from Alpine's mirror and put where Linux
 *	programs look for them (design 5.10.14)
 *
 *	    lxpkg add NAME...      get NAME and what it needs, and put them in
 *	    lxpkg del NAME...      take NAME out, and what only it needed
 *	    lxpkg upgrade          a newer version of each package put in
 *	    lxpkg list             the packages put in
 *	    lxpkg search WORD      the packages of the mirror whose name has WORD
 *	    lxpkg info NAME        what a package put in, file by file
 *
 *	The files go where the package names them, as plain objects: a
 *	path of the object world is a path of objects ("/" links bin, lib,
 *	usr, etc...). The programs land in bin and the libraries in lib, as
 *	/usr/bin, /usr/sbin and /sbin are links to /bin and /usr/lib a link
 *	to /lib (made the first time): the dynamic linker (/lib/ld-musl-*)
 *	finds a library in /lib, the first place it looks. A symbolic link of
 *	a package is a link object (design 7.2).
 *
 *	Nothing is put in until everything this run puts in has been got
 *	and checked (lxp_apk.c): the index by its signature, each package
 *	by the index's checksum of its control and the control's of its
 *	files. A file already there that no package put in stops the run
 *	before anything is written, but for the system's commands in bin
 *	(tsh's sh): those are kept, and the package's goes to ALT_DIR under
 *	its own name instead, for a PATH that puts it first (the GNU grep,
 *	sed or tar a build wants). What each package put in is kept in
 *	/lib/apk/db/installed, and the names asked for in /etc/apk/world,
 *	as apk keeps them; del takes out what the record says. A person who
 *	may not write bin is asked for the administrator's password by the
 *	desktop before the first write (rights).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <tk/typedef.h>
#include <tk/errno.h>
#include <ts/ob.h>
#include "lxpkg.h"

#define DB_PATH		"/lib/apk/db/installed"
#define WORLD_PATH	"/etc/apk/world"
#define ALT_DIR		"/lib/lxpkg/bin"	/* the package's own of a system's command (put_one) */
#define WHY_MAX		256
#define PATH_LEN	1024
#define MAX_PKG		256		/* packages one run puts in at most */

LOCAL CONST char *repos[] = { "main", "community" };
#define NREPO		( (INT)( sizeof(repos) / sizeof(repos[0]) ) )

LOCAL CONST char *mirror = LXP_MIRROR;
LOCAL BOOL	quiet = FALSE;

/* ---------------------------------------------------------------- small things */

LOCAL void die_oom( void )
{
	fprintf(stderr, "lxpkg: out of memory\n");
	exit(1);
}

LOCAL char *dup_s( CONST char *s )
{
	char	*d = strdup(( s != NULL ) ? s : "");

	if ( d == NULL ) die_oom();
	return d;
}

LOCAL void say( CONST char *fmt, CONST char *a, CONST char *b )
{
	if ( quiet ) return;
	printf(fmt, a, b);
	fflush(stdout);
}

/* Whether path is there, not following its last name (a link is there) */
LOCAL BOOL is_there( CONST char *path, struct stat *st )
{
	struct stat	s;

	return ( lstat(path, ( st != NULL ) ? st : &s) == 0 );
}

/* The directories of path made, each one not there yet noted in made (one a line, "F:path") */
LOCAL INT mkdirs( CONST char *path, LXBUF *made )
{
	char	p[PATH_LEN];
	SZ	i;

	if ( strlen(path) >= sizeof(p) ) return -1;
	strcpy(p, path);
	for ( i = 1; p[i] != 0; i++ ) {
		if ( p[i] != '/' ) continue;
		p[i] = 0;
		if ( !is_there(p, NULL) ) {
			if ( mkdir(p, 0755) < 0 && errno != EEXIST ) return -1;
			if ( made != NULL ) {
				(void)lxb_add(made, "F:", 2);
				(void)lxb_add(made, p, (SZ)strlen(p));
				(void)lxb_add(made, "\n", 1);
			}
		}
		p[i] = '/';
	}
	return 0;
}

LOCAL INT write_all( CONST char *path, CONST UB *p, SZ n, UINT mode )
{
	INT	fd;
	SZ	at = 0;

	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, ( mode & 0111 ) ? 0755 : 0644);
	if ( fd < 0 ) return -1;
	while ( at < n ) {
		ssize_t	w = write(fd, p + at, (size_t)( n - at ));

		if ( w <= 0 ) {
			close(fd);
			return -1;
		}
		at += w;
	}
	if ( close(fd) < 0 ) return -1;
	return chmod(path, mode & 0777);
}

LOCAL INT read_all( CONST char *path, LXBUF *b )
{
	char	buf[16384];
	INT	fd;
	ssize_t	r;

	fd = open(path, O_RDONLY);
	if ( fd < 0 ) return -1;
	while ( ( r = read(fd, buf, sizeof(buf)) ) > 0 ) {
		if ( lxb_add(b, buf, r) < E_OK ) die_oom();
	}
	close(fd);
	if ( b->p == NULL && lxb_add(b, "", 0) < E_OK ) die_oom();
	return ( r < 0 ) ? -1 : 0;
}

/* ---------------------------------------------------------------- the index */

typedef struct {
	char	*name, *ver, *csum, *deps, *prov, *desc;
	INT	repo, prio;
} PKG;

LOCAL PKG	*idx = NULL;
LOCAL INT	nidx = 0, maxidx = 0;
LOCAL LXBUF	idx_text[NREPO];

/* The records of one index's text (changed in place: each line ended with 0) */
LOCAL void idx_parse( char *t, INT repo )
{
	PKG	cur;
	char	*line = t;

	memset(&cur, 0, sizeof(cur));
	for ( ;; ) {
		char	*nl = strchr(line, '\n');

		if ( nl != NULL ) *nl = 0;
		if ( line[0] != 0 && line[1] == ':' ) {
			char	*v = line + 2;

			switch ( line[0] ) {
			  case 'P': cur.name = v; break;
			  case 'V': cur.ver = v; break;
			  case 'C': cur.csum = v; break;
			  case 'D': cur.deps = v; break;
			  case 'p': cur.prov = v; break;
			  case 'T': cur.desc = v; break;
			  case 'k': cur.prio = atoi(v); break;
			}
		}
		if ( line[0] == 0 || nl == NULL ) {		/* a record ends at an empty line */
			if ( cur.name != NULL && cur.ver != NULL ) {
				if ( nidx == maxidx ) {
					maxidx = ( maxidx == 0 ) ? 8192 : maxidx * 2;
					idx = (PKG *)realloc(idx, sizeof(PKG) * (size_t)maxidx);
					if ( idx == NULL ) die_oom();
				}
				cur.repo = repo;
				idx[nidx++] = cur;
			}
			memset(&cur, 0, sizeof(cur));
		}
		if ( nl == NULL ) break;
		line = nl + 1;
	}
}

LOCAL BOOL idx_take( CONST LXTENT *e, void *ctx )
{
	if ( strcmp(e->name, "APKINDEX") != 0 ) return TRUE;
	if ( lxb_add((LXBUF *)ctx, e->data, e->size) < E_OK ) die_oom();
	return FALSE;
}

/* Each repository's index got, its signature checked, and read */
LOCAL INT idx_load( void )
{
	char	url[PATH_LEN], why[WHY_MAX];
	INT	i, r;

	for ( i = 0; i < NREPO; i++ ) {
		LXBUF	f = { NULL, 0, 0 };
		SZ	off2, len2, cn;
		UB	*ctl = NULL;
		BOOL	got = FALSE;

		snprintf(url, sizeof(url), "%s/%s/%s/%s/APKINDEX.tar.gz", mirror, LXP_RELEASE, repos[i], LXP_ARCH);
		say("fetch %s\n", url, NULL);
		r = lxp_get(url, &f, why, sizeof(why));
		if ( r < E_OK ) {
			fprintf(stderr, "lxpkg: %s\n", why);
			return r;
		}
		r = lxp_sig_check(f.p, f.n, &off2, &len2, &ctl, &cn, why, sizeof(why));
		if ( r < E_OK ) {
			fprintf(stderr, "lxpkg: the index of %s is refused: %s\n", repos[i], why);
			lxb_free(&f);
			return r;
		}
		lxb_free(&f);
		/* the member is a tar of DESCRIPTION and APKINDEX */
		(void)lxp_tar_each(ctl, cn, idx_take, &idx_text[i]);
		got = ( idx_text[i].p != NULL );
		free(ctl);
		if ( !got ) {
			fprintf(stderr, "lxpkg: the index of %s has no APKINDEX\n", repos[i]);
			return LXP_E_FORM;
		}
	}
	for ( i = 0; i < NREPO; i++ ) idx_parse((char *)idx_text[i].p, i);
	return E_OK;
}

/* The name a dependency or a provision names, its version taken off ("so:libz.so.1=1.3" -> "so:libz.so.1") */
LOCAL void dep_name( CONST char *tok, SZ n, char *out, SZ max )
{
	SZ	k;

	for ( k = 0; k < n && k + 1 < max; k++ ) {
		char	c = tok[k];

		if ( c == '=' || c == '<' || c == '>' || c == '~' ) break;
		out[k] = c;
	}
	out[k] = 0;
}

/* Whether the list of words s (space between) names name */
LOCAL BOOL list_names( CONST char *s, CONST char *name )
{
	char	w[PATH_LEN];

	while ( s != NULL && *s != 0 ) {
		CONST char *e;

		while ( *s == ' ' ) s++;
		e = s;
		while ( *e != 0 && *e != ' ' ) e++;
		if ( e > s ) {
			dep_name(s, (SZ)( e - s ), w, sizeof(w));
			if ( strcmp(w, name) == 0 ) return TRUE;
		}
		s = e;
	}
	return FALSE;
}

/* The package of the index that is or provides name: the newest by that name, else the provider of highest priority */
LOCAL PKG *idx_find( CONST char *name )
{
	PKG	*best = NULL;
	INT	i;

	for ( i = 0; i < nidx; i++ ) {
		if ( strcmp(idx[i].name, name) == 0
		  && ( best == NULL || lxp_vercmp(idx[i].ver, best->ver) > 0 ) ) best = &idx[i];
	}
	if ( best != NULL ) return best;
	for ( i = 0; i < nidx; i++ ) {
		if ( idx[i].prov != NULL && list_names(idx[i].prov, name)
		  && ( best == NULL || idx[i].prio > best->prio ) ) best = &idx[i];
	}
	return best;
}

/* ---------------------------------------------------------------- what is put in */

typedef struct {
	char	*name, *ver, *deps, *prov;
	LXBUF	paths;			/* "R:/path\n" a file or a link, "F:/path\n" a directory it made */
	BOOL	gone;
} INST;

LOCAL INST	*db = NULL;
LOCAL INT	ndb = 0, maxdb = 0;
LOCAL LXBUF	world = { NULL, 0, 0 };

LOCAL INST *db_new( void )
{
	if ( ndb == maxdb ) {
		maxdb = ( maxdb == 0 ) ? 64 : maxdb * 2;
		db = (INST *)realloc(db, sizeof(INST) * (size_t)maxdb);
		if ( db == NULL ) die_oom();
	}
	memset(&db[ndb], 0, sizeof(INST));
	return &db[ndb++];
}

LOCAL INST *db_find( CONST char *name )
{
	INT	i;

	for ( i = 0; i < ndb; i++ ) {
		if ( !db[i].gone && strcmp(db[i].name, name) == 0 ) return &db[i];
	}
	return NULL;
}

/* The package put in that is or provides name */
LOCAL INST *db_provider( CONST char *name )
{
	INT	i;
	INST	*d = db_find(name);

	if ( d != NULL ) return d;
	for ( i = 0; i < ndb; i++ ) {
		if ( !db[i].gone && list_names(db[i].prov, name) ) return &db[i];
	}
	return NULL;
}

LOCAL void db_load( void )
{
	LXBUF	b = { NULL, 0, 0 };
	char	*line, *nl;
	INST	*cur = NULL;

	if ( read_all(DB_PATH, &b) < 0 ) return;
	for ( line = (char *)b.p; line != NULL && *line != 0; line = ( nl != NULL ) ? nl + 1 : NULL ) {
		nl = strchr(line, '\n');
		if ( nl != NULL ) *nl = 0;
		if ( line[0] == 0 ) {
			cur = NULL;
			continue;
		}
		if ( line[1] != ':' ) continue;
		if ( line[0] == 'P' ) {
			cur = db_new();
			cur->name = dup_s(line + 2);
			continue;
		}
		if ( cur == NULL ) continue;
		switch ( line[0] ) {
		  case 'V': cur->ver = dup_s(line + 2); break;
		  case 'D': cur->deps = dup_s(line + 2); break;
		  case 'p': cur->prov = dup_s(line + 2); break;
		  case 'R': case 'F':
			if ( lxb_add(&cur->paths, line, (SZ)strlen(line)) < E_OK || lxb_add(&cur->paths, "\n", 1) < E_OK ) die_oom();
			break;
		}
	}
	lxb_free(&b);
	if ( read_all(WORLD_PATH, &world) < 0 ) world.n = 0;
}

LOCAL INT db_save( void )
{
	LXBUF	b = { NULL, 0, 0 };
	INT	i, r;

	for ( i = 0; i < ndb; i++ ) {
		INST	*d = &db[i];

		if ( d->gone ) continue;
		(void)lxb_add(&b, "P:", 2); (void)lxb_add(&b, d->name, (SZ)strlen(d->name));
		(void)lxb_add(&b, "\nV:", 3); (void)lxb_add(&b, d->ver, (SZ)strlen(d->ver));
		(void)lxb_add(&b, "\nA:" LXP_ARCH "\n", 4 + (SZ)strlen(LXP_ARCH));
		if ( d->deps != NULL && d->deps[0] != 0 ) {
			(void)lxb_add(&b, "D:", 2); (void)lxb_add(&b, d->deps, (SZ)strlen(d->deps)); (void)lxb_add(&b, "\n", 1);
		}
		if ( d->prov != NULL && d->prov[0] != 0 ) {
			(void)lxb_add(&b, "p:", 2); (void)lxb_add(&b, d->prov, (SZ)strlen(d->prov)); (void)lxb_add(&b, "\n", 1);
		}
		if ( d->paths.n > 0 ) (void)lxb_add(&b, d->paths.p, d->paths.n);
		if ( lxb_add(&b, "\n", 1) < E_OK ) die_oom();
	}
	if ( mkdirs(DB_PATH, NULL) < 0 || mkdirs(WORLD_PATH, NULL) < 0 ) {
		lxb_free(&b);
		return -1;
	}
	r = write_all(DB_PATH, ( b.p != NULL ) ? b.p : (CONST UB *)"", b.n, 0644);
	lxb_free(&b);
	if ( r == 0 ) r = write_all(WORLD_PATH, ( world.p != NULL ) ? world.p : (CONST UB *)"", world.n, 0644);
	return r;
}

/* Whether name was asked for (a line of world) */
LOCAL BOOL world_has( CONST char *name )
{
	CONST char *s = ( world.p != NULL ) ? (CONST char *)world.p : "";
	SZ	l = (SZ)strlen(name);

	while ( *s != 0 ) {
		CONST char *nl = strchr(s, '\n');
		SZ	k = ( nl != NULL ) ? (SZ)( nl - s ) : (SZ)strlen(s);

		if ( k == l && strncmp(s, name, (size_t)l) == 0 ) return TRUE;
		s += k + ( nl != NULL ? 1 : 0 );
	}
	return FALSE;
}

LOCAL void world_set( CONST char *name, BOOL on )
{
	LXBUF	nb = { NULL, 0, 0 };
	char	*s = ( world.p != NULL ) ? (char *)world.p : (char *)"", *nl;
	BOOL	had = FALSE;

	for ( ; *s != 0; s = ( nl != NULL ) ? nl + 1 : s + strlen(s) ) {
		SZ	l;

		nl = strchr(s, '\n');
		l = ( nl != NULL ) ? (SZ)( nl - s ) : (SZ)strlen(s);
		if ( l == 0 ) continue;
		if ( (SZ)strlen(name) == l && strncmp(s, name, (size_t)l) == 0 ) {
			had = TRUE;
			if ( !on ) continue;
		}
		(void)lxb_add(&nb, s, l);
		(void)lxb_add(&nb, "\n", 1);
	}
	if ( on && !had ) {
		(void)lxb_add(&nb, name, (SZ)strlen(name));
		(void)lxb_add(&nb, "\n", 1);
	}
	lxb_free(&world);
	world = nb;
}

/* Whether path ("/usr/bin/git") is one a package put in other than skip */
LOCAL INST *owner_of( CONST char *path, CONST INST *skip )
{
	INT	i;
	SZ	l = (SZ)strlen(path);

	for ( i = 0; i < ndb; i++ ) {
		CONST char *s;

		if ( db[i].gone || &db[i] == skip || db[i].paths.p == NULL ) continue;
		for ( s = (CONST char *)db[i].paths.p; ( s = strstr(s, path) ) != NULL; s += l ) {
			if ( s >= (CONST char *)db[i].paths.p + 2 && s[-1] == ':' && s[-2] == 'R' && s[l] == '\n' ) return &db[i];
		}
	}
	return NULL;
}

/* ---------------------------------------------------------------- packages got */

typedef struct {
	PKG	*pk;
	LXBUF	file;			/* the .apk as it came */
	UB	*tar;			/* its files' member unpacked */
	SZ	tarn;
	INST	*old;			/* the version it takes the place of */
	LXBUF	sys;			/* "path\n" of its files the system's commands keep (sys_cmd) */
} GOT;

LOCAL GOT	got[MAX_PKG];
LOCAL INT	ngot = 0;

LOCAL GOT *got_of( CONST PKG *p )
{
	INT	i;

	for ( i = 0; i < ngot; i++ ) {
		if ( got[i].pk == p || strcmp(got[i].pk->name, p->name) == 0 ) return &got[i];
	}
	return NULL;
}

/* datahash of a .PKGINFO */
LOCAL BOOL pkginfo_hash( CONST UB *ctl, SZ n, UB out[32] )
{
	CONST char *p = (CONST char *)ctl, *end = p + n;
	INT	i;

	for ( ; p < end; p++ ) {
		if ( ( p == (CONST char *)ctl || p[-1] == '\n' ) && strncmp(p, "datahash = ", 11) == 0 ) {
			p += 11;
			for ( i = 0; i < 32; i++ ) {
				UINT	v;

				if ( p + 2 > end || sscanf(p, "%2x", &v) != 1 ) return FALSE;
				out[i] = (UB)v;
				p += 2;
			}
			return TRUE;
		}
	}
	return FALSE;
}

/* The package got and checked against the index: nothing of it is kept when it does not agree */
LOCAL INT pkg_get( GOT *g )
{
	char	url[PATH_LEN], why[WHY_MAX], vname[PATH_LEN];
	UB	want[32], sum[32], *ctl = NULL;
	SZ	off2, len2, cn, dlen;
	INT	r;

	snprintf(url, sizeof(url), "%s/%s/%s/%s/%s-%s.apk", mirror, LXP_RELEASE, repos[g->pk->repo], LXP_ARCH,
		 g->pk->name, g->pk->ver);
	snprintf(vname, sizeof(vname), "%s-%s", g->pk->name, g->pk->ver);
	say("fetch %s\n", vname, NULL);
	r = lxp_get(url, &g->file, why, sizeof(why));
	if ( r < E_OK ) {
		fprintf(stderr, "lxpkg: %s\n", why);
		return r;
	}
	r = lxp_sig_check(g->file.p, g->file.n, &off2, &len2, &ctl, &cn, why, sizeof(why));
	if ( r < E_OK ) {
		fprintf(stderr, "lxpkg: %s is refused: %s\n", vname, why);
		return r;
	}
	/* its control, as the index says it is */
	if ( g->pk->csum == NULL || strncmp(g->pk->csum, "Q1", 2) != 0
	  || lxp_b64(g->pk->csum + 2, want, sizeof(want)) != 20 ) {
		fprintf(stderr, "lxpkg: %s: the index gives no checksum of it\n", vname);
		free(ctl);
		return LXP_E_SIGN;
	}
	lxp_sha1(g->file.p + off2, len2, sum);
	if ( memcmp(sum, want, 20) != 0 ) {
		fprintf(stderr, "lxpkg: %s is refused: it is not the one the index names\n", vname);
		free(ctl);
		return LXP_E_SIGN;
	}
	if ( !pkginfo_hash(ctl, cn, want) ) {
		fprintf(stderr, "lxpkg: %s: its control gives no datahash\n", vname);
		free(ctl);
		return LXP_E_SIGN;
	}
	free(ctl);
	/* its files, as its control says they are */
	lxp_sha256(g->file.p + off2 + len2, g->file.n - off2 - len2, sum);
	if ( memcmp(sum, want, 32) != 0 ) {
		fprintf(stderr, "lxpkg: %s is refused: its files are not the ones its control names\n", vname);
		return LXP_E_SIGN;
	}
	r = lxp_gz_member(g->file.p + off2 + len2, g->file.n - off2 - len2, &dlen, &g->tar, &g->tarn);
	if ( r < E_OK || off2 + len2 + dlen != g->file.n ) {
		fprintf(stderr, "lxpkg: %s: its files cannot be read\n", vname);
		return LXP_E_FORM;
	}
	lxb_free(&g->file);
	return E_OK;
}

/* ---------------------------------------------------------------- what a program needs */

/* DT_NEEDED of an ELF of 64 bits, little endian: fn for each */
LOCAL void elf_needed( CONST UB *f, SZ n, void (*fn)( CONST char *name, void *ctx ), void *ctx )
{
	UD	phoff, dynoff = 0, dynsz = 0, strtab = 0, stroff = 0;
	UINT	phnum, phent, i;

#define RD(o, w)	( ( (o) + (w) <= n ) ? ( (w) == 8 ? *(UD *)(void *)( f + (o) ) : (w) == 4 ? (UD)*(UINT *)(void *)( f + (o) ) : (UD)*(UH *)(void *)( f + (o) ) ) : 0 )
	if ( n < 64 || memcmp(f, "\177ELF", 4) != 0 || f[4] != 2 || f[5] != 1 ) return;
	phoff = RD(32, 8);
	phent = (UINT)RD(54, 2);
	phnum = (UINT)RD(56, 2);
	for ( i = 0; i < phnum; i++ ) {
		UD	o = phoff + (UD)i * phent;

		if ( RD(o, 4) == 2 ) {			/* PT_DYNAMIC */
			dynoff = RD(o + 8, 8);
			dynsz = RD(o + 32, 8);
		}
	}
	if ( dynoff == 0 ) return;
	for ( i = 0; (UD)i * 16 + 16 <= dynsz; i++ ) {
		if ( RD(dynoff + (UD)i * 16, 8) == 5 ) strtab = RD(dynoff + (UD)i * 16 + 8, 8);	/* DT_STRTAB */
	}
	/* the string table's address into the file: by the load segment that holds it */
	for ( i = 0; i < phnum; i++ ) {
		UD	o = phoff + (UD)i * phent, va = RD(o + 16, 8), fsz = RD(o + 32, 8);

		if ( RD(o, 4) == 1 && strtab >= va && strtab < va + fsz ) stroff = RD(o + 8, 8) + ( strtab - va );
	}
	if ( stroff == 0 ) return;
	for ( i = 0; (UD)i * 16 + 16 <= dynsz; i++ ) {
		UD	tag = RD(dynoff + (UD)i * 16, 8), v = RD(dynoff + (UD)i * 16 + 8, 8);

		if ( tag == 0 ) break;
		if ( tag == 1 && stroff + v < n ) fn((CONST char *)f + stroff + v, ctx);	/* DT_NEEDED */
	}
#undef RD
}

/* Whether a library of that name is put in, or comes with a package got */
LOCAL BOOL lib_have( CONST char *name )
{
	char	p[PATH_LEN];

	if ( strncmp(name, "libc.musl-", 10) == 0 ) return TRUE;	/* the dynamic linker itself */
	snprintf(p, sizeof(p), "/usr/lib/%s", name);
	if ( owner_of(p, NULL) != NULL ) return TRUE;
	snprintf(p, sizeof(p), "/lib/%s", name);
	return ( owner_of(p, NULL) != NULL );
}

typedef struct {
	LXBUF	miss;			/* names, one a line */
	CONST char *in;
} NEEDCTX;

LOCAL BOOL got_has_lib( CONST char *name );

LOCAL void need_one( CONST char *name, void *ctx )
{
	NEEDCTX	*c = (NEEDCTX *)ctx;

	if ( lib_have(name) || got_has_lib(name) ) return;
	(void)lxb_add(&c->miss, name, (SZ)strlen(name));
	(void)lxb_add(&c->miss, "\n", 1);
}

typedef struct {
	CONST char *name;
	BOOL	found;
} LIBFIND;

LOCAL BOOL lib_find( CONST LXTENT *e, void *ctx )
{
	LIBFIND	*l = (LIBFIND *)ctx;
	CONST char *b = strrchr(e->name, '/');

	b = ( b != NULL ) ? b + 1 : e->name;
	if ( ( strncmp(e->name, "lib/", 4) == 0 || strncmp(e->name, "usr/lib/", 8) == 0 ) && strcmp(b, l->name) == 0 ) {
		l->found = TRUE;
		return FALSE;
	}
	return TRUE;
}

LOCAL BOOL got_has_lib( CONST char *name )
{
	LIBFIND	l;
	INT	i;

	l.name = name;
	l.found = FALSE;
	for ( i = 0; i < ngot && !l.found; i++ ) {
		if ( got[i].tar != NULL ) (void)lxp_tar_each(got[i].tar, got[i].tarn, lib_find, &l);
	}
	return l.found;
}

LOCAL BOOL need_scan( CONST LXTENT *e, void *ctx )
{
	if ( e->type == '0' && e->size > 64 && memcmp(e->data, "\177ELF", 4) == 0 ) {
		elf_needed(e->data, e->size, need_one, ctx);
	}
	return TRUE;
}

/* ---------------------------------------------------------------- choosing what to get */

LOCAL INT want( CONST char *name, BOOL upgrade );

/* What p depends on, each wanted */
LOCAL INT want_deps( CONST char *deps )
{
	char	w[PATH_LEN];
	CONST char *s = deps;
	INT	r;

	while ( s != NULL && *s != 0 ) {
		CONST char *e;

		while ( *s == ' ' ) s++;
		e = s;
		while ( *e != 0 && *e != ' ' ) e++;
		if ( e > s && *s != '!' ) {
			dep_name(s, (SZ)( e - s ), w, sizeof(w));
			r = want(w, FALSE);
			if ( r < E_OK ) return r;
		}
		s = e;
	}
	return E_OK;
}

LOCAL INT want( CONST char *name, BOOL upgrade )
{
	PKG	*p;
	INST	*d;

	d = db_provider(name);
	if ( d != NULL && !upgrade ) return E_OK;
	p = idx_find(name);
	if ( p == NULL ) {
		if ( d != NULL ) return E_OK;
		fprintf(stderr, "lxpkg: no package is or provides %s\n", name);
		return E_NOEXS;
	}
	if ( got_of(p) != NULL ) return E_OK;
	d = db_find(p->name);
	if ( d != NULL && lxp_vercmp(p->ver, d->ver) <= 0 ) return E_OK;
	if ( ngot == MAX_PKG ) {
		fprintf(stderr, "lxpkg: more than %d packages at once\n", MAX_PKG);
		return E_LIMIT;
	}
	memset(&got[ngot], 0, sizeof(GOT));
	got[ngot].pk = p;
	got[ngot].old = d;
	ngot++;
	return want_deps(p->deps);
}

/* Every package chosen got and checked, and the libraries their programs need looked for */
LOCAL INT get_all( void )
{
	INT	i, r, done = 0, fetched = 0;

	for ( ;; ) {
		/* those chosen since the last round got, then looked into; what they need is chosen in turn */
		for ( i = fetched; i < ngot; i++ ) {
			r = pkg_get(&got[i]);
			if ( r < E_OK ) return r;
		}
		fetched = ngot;
		for ( ; done < fetched; done++ ) {
			NEEDCTX	c;
			char	*s, *nl, w[PATH_LEN];

			memset(&c, 0, sizeof(c));
			(void)lxp_tar_each(got[done].tar, got[done].tarn, need_scan, &c);
			for ( s = (char *)c.miss.p; s != NULL && *s != 0; s = nl + 1 ) {
				nl = strchr(s, '\n');
				*nl = 0;
				snprintf(w, sizeof(w), "so:%s", s);
				if ( idx_find(w) == NULL ) {
					fprintf(stderr, "lxpkg: %s needs %s, which no package provides\n", got[done].pk->name, s);
					continue;
				}
				r = want(w, FALSE);
				if ( r < E_OK ) {
					lxb_free(&c.miss);
					return r;
				}
			}
			lxb_free(&c.miss);
		}
		if ( done == ngot ) break;
	}
	return E_OK;
}

/* ---------------------------------------------------------------- putting in */

/* A name of a package's files that is put in: not its control, signature or scripts */
LOCAL BOOL is_payload( CONST char *name )
{
	return ( name[0] != 0 && name[0] != '.' );
}

typedef struct {
	GOT	*g;
	INT	err;
	char	clash[PATH_LEN];
	LXBUF	*rec;			/* "R:" and "F:" lines of what is written */
	BOOL	denied;			/* the write failed as not allowed: the rights may have gone */
	BOOL	quiet;			/* such a failure not told: the package is put in again */
} PUTCTX;

/*
 * Whether path names one of the system's commands: in bin (by what its
 * box resolves to: /usr/bin and /sbin lead there) and executable. The
 * system's own (tsh's sh, the commands of 5.8.7) stays where a package
 * has the same name, as bash's /bin/sh of BusyBox: what the system's
 * programs run is not changed by a package.
 */
LOCAL BOOL sys_cmd( CONST char *path )
{
	char		d[PATH_LEN], *r, *sl;
	struct stat	st;
	BOOL		in_bin;

	if ( strlen(path) >= sizeof(d) ) return FALSE;
	strcpy(d, path);
	sl = strrchr(d, '/');
	if ( sl == NULL ) return FALSE;
	if ( sl == d ) sl[1] = 0;
	else *sl = 0;
	r = realpath(d, NULL);
	if ( r == NULL ) return FALSE;
	in_bin = ( strcmp(r, "/bin") == 0 );
	free(r);
	return ( in_bin && stat(path, &st) == 0 && S_ISREG(st.st_mode) && ( st.st_mode & 0111 ) != 0 );
}

/*
 * The name a file of a package comes to once /usr/bin, /usr/sbin and
 * /sbin are links to /bin and /usr/lib to /lib (merged_links): those
 * links are made only after every package is looked over, so on the
 * first run /usr/bin/env is not there yet, though /bin/env is
 */
LOCAL void merged_name( CONST char *path, char *out, SZ max )
{
	static CONST char *mv[][2] = {
		{ "/usr/bin/", "/bin/" }, { "/usr/sbin/", "/bin/" }, { "/sbin/", "/bin/" }, { "/usr/lib/", "/lib/" }
	};
	INT	i;

	for ( i = 0; i < 4; i++ ) {
		SZ	n = (SZ)strlen(mv[i][0]);

		if ( strncmp(path, mv[i][0], n) == 0 ) {
			snprintf(out, max, "%s%s", mv[i][1], path + n);
			return;
		}
	}
	snprintf(out, max, "%s", path);
}

/* Every file of the package: there already, by a package other than the one it replaces? */
LOCAL BOOL check_one( CONST LXTENT *e, void *ctx )
{
	PUTCTX	*c = (PUTCTX *)ctx;
	char	p[PATH_LEN], q[PATH_LEN];
	struct stat st;
	SZ	l;

	if ( !is_payload(e->name) || e->type == '5' ) return TRUE;
	snprintf(p, sizeof(p), "/%s", e->name);
	l = (SZ)strlen(p);
	while ( l > 1 && p[l - 1] == '/' ) p[--l] = 0;
	merged_name(p, q, sizeof(q));
	if ( is_there(q, &st) && owner_of(p, c->g->old) == NULL && owner_of(q, c->g->old) == NULL
	  && !S_ISDIR(st.st_mode) ) {
		if ( sys_cmd(q) ) {
			say("%s is the system's command: it is kept, the package's goes to " ALT_DIR "\n", p, NULL);
			(void)lxb_add(&c->g->sys, p, l);
			(void)lxb_add(&c->g->sys, "\n", 1);
			return TRUE;
		}
		strcpy(c->clash, p);
		c->err = -1;
		return FALSE;
	}
	return TRUE;
}

/* "." and ".." taken out of an absolute path, by its words only */
LOCAL void path_clean( char *path )
{
	char	*r = path, *w = path, *s;

	while ( *r != 0 ) {
		while ( *r == '/' ) r++;
		if ( *r == 0 ) break;
		s = r;
		while ( *r != 0 && *r != '/' ) r++;
		if ( r - s == 1 && s[0] == '.' ) continue;
		if ( r - s == 2 && s[0] == '.' && s[1] == '.' ) {
			while ( w > path && *--w != '/' ) ;
			continue;
		}
		*w++ = '/';
		memmove(w, s, (SZ)( r - s ));
		w += r - s;
	}
	if ( w == path ) *w++ = '/';
	*w = 0;
}

/*
 * Whether path is one of the system's commands kept by check_one; then
 * alt is where the package's own goes: ALT_DIR and its last name
 */
LOCAL BOOL kept_sys( CONST PUTCTX *c, CONST char *path, char *alt, SZ max )
{
	CONST char	*k, *b = (CONST char *)c->g->sys.p;
	SZ		l = (SZ)strlen(path);

	if ( b == NULL ) return FALSE;
	for ( k = strstr(b, path); k != NULL; k = strstr(k + 1, path) ) {
		if ( ( k == b || k[-1] == '\n' ) && k[l] == '\n' ) {
			snprintf(alt, max, ALT_DIR "/%s", strrchr(path, '/') + 1);
			return TRUE;
		}
	}
	return FALSE;
}

LOCAL BOOL put_one( CONST LXTENT *e, void *ctx )
{
	PUTCTX	*c = (PUTCTX *)ctx;
	char	p[PATH_LEN], t[PATH_LEN], a[PATH_LEN], m[PATH_LEN], b[PATH_LEN];
	CONST char *lk;
	BOOL	alt;
	SZ	l;

	if ( !is_payload(e->name) ) return TRUE;
	snprintf(p, sizeof(p), "/%s", e->name);
	l = (SZ)strlen(p);
	while ( l > 1 && p[l - 1] == '/' ) p[--l] = 0;
	lk = e->link;
	alt = ( e->type != '5' && kept_sys(c, p, a, sizeof(a)) );
	if ( alt && ( e->type == '1' || e->type == '2' ) ) {
		/*
		 * A link is read from where the package named it, not from
		 * ALT_DIR; one to another kept command goes to that one's place
		 * in ALT_DIR, and one to itself there (/bin/tar to /usr/bin/tar)
		 * is not made, as the file is there by its name
		 */
		if ( e->type == '1' ) {
			snprintf(m, sizeof(m), "/%s", lk);
		} else if ( lk[0] == '/' ) {
			snprintf(m, sizeof(m), "%s", lk);
		} else {
			merged_name(p, t, sizeof(t));
			*strrchr(t, '/') = 0;
			if ( snprintf(m, sizeof(m), "%s/%s", t, lk) >= (INT)sizeof(m) ) {
				errno = ENAMETOOLONG;
				goto fail;
			}
		}
		path_clean(m);
		if ( kept_sys(c, m, t, sizeof(t)) || ( merged_name(m, b, sizeof(b)), kept_sys(c, b, t, sizeof(t)) ) ) {
			if ( strcmp(t, a) == 0 ) return TRUE;
		} else {
			strcpy(t, m);
		}
		lk = t;
	}
	if ( alt ) {
		strcpy(p, a);
		l = (SZ)strlen(p);
	}
	if ( mkdirs(p, c->rec) < 0 ) goto fail;
	switch ( e->type ) {
	  case '5':
		if ( !is_there(p, NULL) ) {
			if ( mkdir(p, 0755) < 0 ) goto fail;
			(void)lxb_add(c->rec, "F:", 2);
			(void)lxb_add(c->rec, p, l);
			(void)lxb_add(c->rec, "\n", 1);
		}
		return TRUE;
	  case '0':
		if ( write_all(p, e->data, e->size, e->mode) < 0 ) goto fail;
		break;
	  case '1':				/* a second name: a link to the first */
		if ( !alt ) {
			snprintf(t, sizeof(t), "/%s", e->link);
			if ( kept_sys(c, t, m, sizeof(m)) ) strcpy(t, m);
			lk = t;
		}
		/* fall through */
	  case '2':
		if ( is_there(p, NULL) ) (void)unlink(p);
		if ( symlink(lk, p) < 0 ) goto fail;
		break;
	  default:
		return TRUE;			/* a device or a pipe: none in a package of programs */
	}
	(void)lxb_add(c->rec, "R:", 2);
	(void)lxb_add(c->rec, p, l);
	(void)lxb_add(c->rec, "\n", 1);
	return TRUE;
  fail:
	c->denied = ( errno == EACCES || errno == EPERM );
	c->err = -1;
	if ( c->quiet && c->denied ) return FALSE;	/* tried again once the rights are back */
	fprintf(stderr, "lxpkg: cannot write %s: %s\n", p, strerror(errno));
	return FALSE;
}

/* /usr/bin, /usr/sbin and /sbin links to /bin, /usr/lib a link to /lib */
LOCAL INT merged_links( void )
{
	static CONST char *ln[][2] = {
		{ "/usr/bin", "/bin" }, { "/usr/sbin", "/bin" }, { "/sbin", "/bin" }, { "/usr/lib", "/lib" }
	};
	INT	i;

	if ( !is_there("/lib", NULL) && mkdir("/lib", 0755) < 0 ) return -1;
	if ( !is_there("/usr", NULL) && mkdir("/usr", 0755) < 0 ) return -1;
	for ( i = 0; i < 4; i++ ) {
		if ( !is_there(ln[i][0], NULL) && symlink(ln[i][1], ln[i][0]) < 0 ) return -1;
	}
	return 0;
}

/* The paths of rec ("R:" lines) not in keep taken out */
LOCAL void take_out( CONST LXBUF *rec, CONST LXBUF *keep, CONST INST *self )
{
	char	*copy, *s, *nl;
	INT	pass;

	if ( rec->p == NULL ) return;
	copy = dup_s((CONST char *)rec->p);
	/* the files and links first, then the directories it made, the deepest first */
	for ( pass = 0; pass < 2; pass++ ) {
		for ( s = copy; *s != 0; s = nl + 1 ) {
			nl = strchr(s, '\n');
			if ( nl == NULL ) break;
			*nl = 0;
			if ( pass == 0 && s[0] == 'R' && ( keep == NULL || keep->p == NULL || strstr((CONST char *)keep->p, s) == NULL )
			  && owner_of(s + 2, self) == NULL ) {
				(void)unlink(s + 2);
			}
			*nl = '\n';
		}
	}
	/* directories: from the last made back */
	{
		char	*end = copy + strlen(copy);

		while ( end > copy ) {
			char	*b = end - 1;

			while ( b > copy && b[-1] != '\n' ) b--;
			if ( b[0] == 'F' ) {
				end[-1] = 0;
				(void)rmdir(b + 2);
			}
			end = b;
		}
	}
	free(copy);
}

LOCAL BOOL rights_again( void );

/*
 * Each package got put in, its record made; on a failure what this run
 * wrote is taken out again. The administrator's rights last OB_ADM_MS
 * from when they were given, and a run that writes many packages on a
 * slow machine outlasts them: each package starts with the rights made
 * sure of, and one whose write was not allowed half way is taken out
 * and put in once more after they are asked for again.
 */
LOCAL INT put_all( void )
{
	PUTCTX	c;
	INT	i, j, again;
	LXBUF	*recs;

	for ( i = 0; i < ngot; i++ ) {
		memset(&c, 0, sizeof(c));
		c.g = &got[i];
		(void)lxp_tar_each(got[i].tar, got[i].tarn, check_one, &c);
		if ( c.err < 0 ) {
			fprintf(stderr, "lxpkg: %s is there already and no package put it in: nothing is put in\n", c.clash);
			return -1;
		}
	}
	if ( merged_links() < 0 ) {
		fprintf(stderr, "lxpkg: cannot make /lib, /usr and their links (%s): run it as an administrator\n",
			strerror(errno));
		return -1;
	}
	recs = (LXBUF *)calloc((size_t)ngot, sizeof(LXBUF));
	if ( recs == NULL ) die_oom();
	for ( i = 0; i < ngot; i++ ) {
		memset(&c, 0, sizeof(c));
		c.g = &got[i];
		c.rec = &recs[i];
		say("put in %s-%s\n", got[i].pk->name, got[i].pk->ver);
		for ( again = 0; ; again++ ) {
			(void)rights_again();
			c.quiet = ( again == 0 );
			(void)lxp_tar_each(got[i].tar, got[i].tarn, put_one, &c);
			if ( c.err >= 0 || !c.denied || again > 0 ) break;
			if ( !rights_again() ) {	/* asked for again before what it wrote is taken out */
				fprintf(stderr, "lxpkg: cannot write the files of %s: %s\n", got[i].pk->name, strerror(EACCES));
				break;
			}
			take_out(&recs[i], NULL, NULL);
			lxb_free(&recs[i]);
			memset(&recs[i], 0, sizeof(recs[i]));
			c.err = 0;
			c.denied = FALSE;
		}
		if ( c.err < 0 ) {
			for ( j = i; j >= 0; j-- ) take_out(&recs[j], NULL, NULL);
			return -1;
		}
	}
	for ( i = 0; i < ngot; i++ ) {
		INST	*d = got[i].old;

		if ( d != NULL ) {
			take_out(&d->paths, &recs[i], d);	/* what the old version had and the new one has not */
			lxb_free(&d->paths);
			free(d->ver);
		} else {
			d = db_new();
			d->name = dup_s(got[i].pk->name);
		}
		d->ver = dup_s(got[i].pk->ver);
		d->deps = dup_s(got[i].pk->deps);
		d->prov = dup_s(got[i].pk->prov);
		d->paths = recs[i];
	}
	free(recs);
	return 0;
}

/* ---------------------------------------------------------------- the commands */

/*
 * The rights to write bin, which is the system's and an administrator's
 * to write: a process that may not is given them for a while by the
 * desktop, which asks the person for the administrator's password in a
 * panel of its own (lib/libts/ts_admin.c, DT_RQ_ADMIN). The password
 * never comes here. Asked just before the first write, and again when
 * the rights given have gone by (OB_ADM_MS) while it still writes. Not
 * asked again once there is no desktop to ask or the person said no:
 * the writes then go on and fail.
 */
LOCAL CONST char	*rights_what = NULL;	/* what the panel says they are for; NULL: not asked yet */
LOCAL BOOL		rights_off = FALSE;

/* Whether bin can be written now: a file made there and taken away; errno says why not */
LOCAL BOOL rights_held( void )
{
	static CONST char	probe[] = "/bin/.lxpkg-rights";
	INT			fd;

	fd = open(probe, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if ( fd < 0 ) return FALSE;
	close(fd);
	(void)unlink(probe);
	return TRUE;
}

LOCAL void rights( CONST char *what )
{
	ER	er;

	rights_what = what;
	if ( rights_off || rights_held() ) return;
	if ( errno != EACCES && errno != EPERM ) return;
	say("%s\n", "asking for the administrator's rights", NULL);
	er = lxp_admin_ask(what);
	if ( er < E_OK ) {
		rights_off = TRUE;
		if ( er != E_NOEXS ) {
			fprintf(stderr, "lxpkg: the administrator's rights were not given (%s)\n",
				( er == E_ABORT ) ? "the panel was put away" : ( er == E_OACV ) ? "the password was wrong" : "error");
		}
	}
}

/* The rights made sure of before more is written, asked for again when they have gone: whether bin can be written */
LOCAL BOOL rights_again( void )
{
	if ( rights_what == NULL ) return FALSE;
	rights(rights_what);
	return rights_held();
}

/* The exit code of a fetch from the mirror that failed: the mirror not reached, or what it gave refused */
LOCAL INT got_exit( INT r )
{
	return ( r == LXP_E_NET || r == LXP_E_NOTFOUND || r == LXP_E_HTTP ) ? LXP_EXIT_NET : LXP_EXIT_FAIL;
}

/* The exit code of a write that failed: the rights refused, or another reason */
LOCAL INT put_exit( void )
{
	return rights_off ? LXP_EXIT_RIGHTS : LXP_EXIT_FAIL;
}

LOCAL INT cmd_add( INT ac, char **av, BOOL upgrade )
{
	INT	i, r;

	db_load();
	if ( ( r = idx_load() ) < E_OK ) return got_exit(r);
	if ( upgrade ) {
		INT	n = ndb;

		for ( i = 0; i < n; i++ ) {
			if ( !db[i].gone && want(db[i].name, TRUE) < E_OK ) return LXP_EXIT_FAIL;
		}
	}
	for ( i = 0; i < ac; i++ ) {
		if ( want(av[i], FALSE) < E_OK ) return LXP_EXIT_FAIL;
	}
	if ( ngot == 0 ) {
		say("%s\n", upgrade ? "nothing to upgrade" : "already put in", NULL);
		for ( i = 0; i < ac; i++ ) world_set(av[i], TRUE);
		rights("Alpine Linuxのパッケージの記録");
		return ( db_save() < 0 ) ? put_exit() : 0;
	}
	r = get_all();
	if ( r < E_OK ) {
		fprintf(stderr, "lxpkg: nothing is put in\n");
		return got_exit(r);
	}
	rights("Alpine Linuxのパッケージを入れる");
	if ( put_all() < 0 ) return put_exit();
	for ( i = 0; i < ac; i++ ) {
		PKG	*p = idx_find(av[i]);

		world_set(( p != NULL ) ? p->name : av[i], TRUE);
	}
	(void)rights_again();
	if ( db_save() < 0 ) {
		fprintf(stderr, "lxpkg: cannot write %s: %s\n", DB_PATH, strerror(errno));
		return put_exit();
	}
	say("%s\n", "done", NULL);
	return 0;
}

/* Whether a package that stays depends on d */
LOCAL INST *needed_by( CONST INST *d )
{
	char	w[PATH_LEN];
	INT	i;

	for ( i = 0; i < ndb; i++ ) {
		CONST char *s = db[i].deps;

		if ( db[i].gone || &db[i] == d ) continue;
		while ( s != NULL && *s != 0 ) {
			CONST char *e;

			while ( *s == ' ' ) s++;
			e = s;
			while ( *e != 0 && *e != ' ' ) e++;
			if ( e > s && *s != '!' ) {
				dep_name(s, (SZ)( e - s ), w, sizeof(w));
				if ( strcmp(w, d->name) == 0 || list_names(d->prov, w) ) return &db[i];
			}
			s = e;
		}
	}
	return NULL;
}

LOCAL INT cmd_del( INT ac, char **av )
{
	INT	i;
	BOOL	more;

	db_load();
	for ( i = 0; i < ac; i++ ) {
		INST	*d = db_find(av[i]), *by;

		if ( d == NULL ) {
			fprintf(stderr, "lxpkg: %s is not put in\n", av[i]);
			return 1;
		}
		world_set(av[i], FALSE);
		d->gone = TRUE;
		by = needed_by(d);
		d->gone = FALSE;
		if ( by != NULL && world_has(by->name) ) {
			fprintf(stderr, "lxpkg: %s is needed by %s\n", av[i], by->name);
			return 1;
		}
	}
	rights("Alpine Linuxのパッケージを取り除く");
	/* what nothing asked for and nothing that stays needs goes too */
	do {
		more = FALSE;
		for ( i = 0; i < ndb; i++ ) {
			INST	*d = &db[i];

			if ( d->gone || world_has(d->name) ) continue;
			d->gone = TRUE;
			if ( needed_by(d) != NULL ) {
				d->gone = FALSE;
				continue;
			}
			d->gone = FALSE;
			say("take out %s-%s\n", d->name, d->ver);
			d->gone = TRUE;
			take_out(&d->paths, NULL, d);
			more = TRUE;
		}
	} while ( more );
	if ( db_save() < 0 ) {
		fprintf(stderr, "lxpkg: cannot write %s: %s\n", DB_PATH, strerror(errno));
		return put_exit();
	}
	return 0;
}

LOCAL INT cmd_list( void )
{
	INT	i;

	db_load();
	for ( i = 0; i < ndb; i++ ) {
		printf("%s-%s%s\n", db[i].name, db[i].ver, world_has(db[i].name) ? "" : " (needed)");
	}
	return 0;
}

LOCAL INT cmd_search( CONST char *word )
{
	INT	i, r;

	if ( ( r = idx_load() ) < E_OK ) return got_exit(r);
	for ( i = 0; i < nidx; i++ ) {
		if ( strstr(idx[i].name, word) != NULL ) {
			printf("%s-%s  %s\n", idx[i].name, idx[i].ver, ( idx[i].desc != NULL ) ? idx[i].desc : "");
		}
	}
	return 0;
}

LOCAL INT cmd_info( CONST char *name )
{
	INST	*d;
	CONST char *s;

	db_load();
	d = db_find(name);
	if ( d == NULL ) {
		fprintf(stderr, "lxpkg: %s is not put in\n", name);
		return 1;
	}
	printf("%s-%s\n", d->name, d->ver);
	for ( s = (CONST char *)d->paths.p; s != NULL && *s != 0; ) {
		CONST char *nl = strchr(s, '\n');

		if ( s[0] == 'R' ) printf("  %.*s\n", (int)( ( nl != NULL ? nl : s + strlen(s) ) - s - 2 ), s + 2);
		s = ( nl != NULL ) ? nl + 1 : s + strlen(s);
	}
	return 0;
}

LOCAL INT etc_synced( INT code )
{
	(void)ob_syn_etc();
	return code;
}

LOCAL void usage( void )
{
	fprintf(stderr, "usage: lxpkg add NAME... | del NAME... | upgrade | list | search WORD | info NAME\n"
			"  (packages of Alpine Linux " LXP_RELEASE ", " LXP_ARCH ")\n");
}

int main( int ac, char **av )
{
	INT	a = 1;

	while ( a < ac && av[a][0] == '-' ) {
		if ( strcmp(av[a], "-q") == 0 ) {
			quiet = TRUE;
			a++;
#ifdef LXPKG_TEST
		} else if ( strcmp(av[a], "-m") == 0 && a + 1 < ac ) {
			mirror = av[a + 1];		/* the tests' copy of the mirror */
			a += 2;
#endif
		} else {
			usage();
			return 2;
		}
	}
	if ( a >= ac ) {
		usage();
		return 2;
	}
	/*
	 * After the programs of /bin changed, the kernel writes /etc/passwd
	 * again: its shell field names /bin/bash while there is one (design
	 * 8.7.10). Asked whether or not all went well, as part may be in.
	 */
	if ( strcmp(av[a], "add") == 0 && a + 1 < ac ) return etc_synced(cmd_add(ac - a - 1, av + a + 1, FALSE));
	if ( strcmp(av[a], "upgrade") == 0 ) return etc_synced(cmd_add(ac - a - 1, av + a + 1, TRUE));
	if ( strcmp(av[a], "del") == 0 && a + 1 < ac ) return etc_synced(cmd_del(ac - a - 1, av + a + 1));
	if ( strcmp(av[a], "list") == 0 ) return cmd_list();
	if ( strcmp(av[a], "search") == 0 && a + 1 < ac ) return cmd_search(av[a + 1]);
	if ( strcmp(av[a], "info") == 0 && a + 1 < ac ) return cmd_info(av[a + 1]);
	usage();
	return 2;
}
