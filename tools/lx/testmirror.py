#!/usr/bin/env python3
#
# testmirror.py -- a copy of Alpine Linux's mirror for the tests of lxpkg
#
# Copyright (C) 2026 satromi
# This software is distributed under the T-License 2.2.
#
# Fetches, once, the signed indexes of Alpine Linux v3.21 (main and
# community) for one architecture and the packages "lxpkg add git bash"
# and "lxpkg add bash curl git ripgrep coreutils" (the script that brings
# in Claude Code, design 11.35.6) and "lxpkg add python3" (the test of the locks
# of files, design 7.2.6) get, choosing them as lxpkg does (application/lxpkg/lxp_main.c):
# the dependencies of the index and the libraries the programs need.
# Each index's signature is checked with the keys lxpkg carries
# (application/lxpkg/lxp_keys.c, by openssl), each package against the
# index's checksum of its control. Under $OUT:
#
#	alpine/v3.21/{main,community}/ARCH/...	the copy as the mirror has it
#	alpine-badidx/v3.21/main/ARCH/APKINDEX.tar.gz
#		the index with one byte of its signed part changed
#	alpine-badapk/v3.21/main/ARCH/git-VER.apk
#		git with one byte of its files changed
#
# The host's test server answers them (tools/httpd_test.py) when the
# make of the test disk (KTEST=1 NET=user) finds $OUT; nothing of it
# goes into an image. The packages keep their own licences.
#
# Usage: testmirror.py [--build] [ARCH]	ARCH is aarch64 (the default) or x86_64.
#   OUT may be set; by default $HOME/tessronos-lx-test-mirror-ARCH.
#   --build: the packages the build of TessronOS uses on TessronOS (the
#   list PKGS of tools/lx/devsetup.sh) instead, for the test of the build
#   (ktest lx, part lxdev, LX_TEST_MIRROR=...); by default into
#   $HOME/tessronos-lx-test-mirror-build-ARCH.
#

import base64
import hashlib
import io
import os
import re
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zlib

REL = 'v3.21'
REPOS = ('main', 'community')
WANT = ('git', 'bash', 'curl', 'ripgrep', 'coreutils', 'python3')
MIRROR = os.environ.get('ALPINE_MIRROR', 'https://dl-cdn.alpinelinux.org/alpine')
TOP = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def fetch(url, dest):
    if os.path.isfile(dest):
        return open(dest, 'rb').read()
    sys.stderr.write('testmirror: fetch %s\n' % url)
    req = urllib.request.Request(url, headers={'User-Agent': 'lxpkg-test'})
    with urllib.request.urlopen(req, timeout=120) as r:
        data = r.read()
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    with open(dest + '.part', 'wb') as f:
        f.write(data)
    os.replace(dest + '.part', dest)
    return data


def members(data):
    """(offset, length, unpacked) of each gzip member, in order."""
    out, at = [], 0
    while at < len(data):
        d = zlib.decompressobj(31)
        raw = d.decompress(data[at:])
        used = len(data) - at - len(d.unused_data)
        out.append((at, used, raw))
        at += used
    return out


def tar_entries(raw):
    """The entries of a tar that may lack its end (the cut tars of an apk)."""
    t = tarfile.open(fileobj=io.BytesIO(raw + b'\0' * 1024), mode='r:')
    for m in t.getmembers():
        data = t.extractfile(m).read() if m.isfile() else b''
        yield m, data


def keys(arch):
    """The PEM keys lxpkg carries for arch, by file name."""
    src = open(os.path.join(TOP, 'application', 'lxpkg', 'lxp_keys.c'), encoding='utf-8').read()
    part = src.split('#if defined(__%s__)' % arch, 1)[1].split('#endif', 1)[0].split('#elif', 1)[0]
    out = {}
    for name, body in re.findall(r'\{ "([^"]+)",\s*((?:\s*"[^"]*"\s*)+)\}', part):
        pem = ''.join(re.findall(r'"([^"]*)"', body)).replace('\\n', '\n')
        out[name] = pem
    return out


def sig_check(data, arch, what):
    """The first member's signature over the second member checked; the second's tar returned."""
    ms = members(data)
    sig = None
    for m, d in tar_entries(ms[0][2]):
        if m.name.startswith('.SIGN.'):
            sig = (m.name, d)
    if sig is None:
        sys.exit('testmirror: %s has no signature' % what)
    kind, _, kname = sig[0][len('.SIGN.'):].partition('.')
    ks = keys(arch)
    if kname not in ks:
        sys.exit('testmirror: %s is signed with a key lxpkg does not carry: %s' % (what, kname))
    off, n, raw = ms[1]
    with tempfile.TemporaryDirectory() as td:
        open(os.path.join(td, 'k'), 'w').write(ks[kname])
        open(os.path.join(td, 's'), 'wb').write(sig[1])
        open(os.path.join(td, 'd'), 'wb').write(data[off:off + n])
        md = '-sha256' if kind == 'RSA256' else '-sha1'
        r = subprocess.run(['openssl', 'dgst', md, '-verify', os.path.join(td, 'k'), '-signature',
                            os.path.join(td, 's'), os.path.join(td, 'd')], capture_output=True)
    if r.returncode != 0:
        sys.exit('testmirror: the signature of %s does not agree' % what)
    return ms


def index_parse(text, repo):
    out, cur = [], {}
    for line in text.split('\n') + ['']:
        if not line:
            if 'P' in cur and 'V' in cur:
                cur['repo'] = repo
                out.append(cur)
            cur = {}
        elif len(line) > 1 and line[1] == ':':
            cur[line[0]] = line[2:]
    return out


def dep_name(tok):
    return re.split(r'[=<>~]', tok, 1)[0]


def vkey(v):
    """Enough of apk's order of versions for the packages of one release."""
    return [int(x) if x.isdigit() else x for x in re.findall(r'\d+|[a-z]+', v)]


def elf_needed(f):
    import struct
    if len(f) < 64 or f[:4] != b'\x7fELF' or f[4] != 2 or f[5] != 1:
        return []
    phoff, = struct.unpack_from('<Q', f, 32)
    phent, phnum = struct.unpack_from('<HH', f, 54)
    ph = [struct.unpack_from('<IIQQQQQQ', f, phoff + i * phent) for i in range(phnum)]
    dyn = [p for p in ph if p[0] == 2]
    if not dyn:
        return []
    doff, dsz = dyn[0][2], dyn[0][5]
    ents = [struct.unpack_from('<QQ', f, doff + i * 16) for i in range(dsz // 16)]
    strtab = [v for t, v in ents if t == 5]
    if not strtab:
        return []
    stroff = None
    for p in ph:
        if p[0] == 1 and p[3] <= strtab[0] < p[3] + p[5]:
            stroff = p[2] + strtab[0] - p[3]
    if stroff is None:
        return []
    out = []
    for t, v in ents:
        if t == 0:
            break
        if t == 1:
            e = f.index(b'\0', stroff + v)
            out.append(f[stroff + v:e].decode())
    return out


def dev_pkgs():
    """The packages tools/lx/devsetup.sh puts in: its line PKGS="..."."""
    src = open(os.path.join(TOP, 'tools', 'lx', 'devsetup.sh'), encoding='utf-8').read()
    m = re.search(r'^PKGS="([^"]*)"', src, re.M)
    if m is None:
        sys.exit('testmirror: no PKGS="..." in tools/lx/devsetup.sh')
    return tuple(m.group(1).split())


def main():
    args = sys.argv[1:]
    build = '--build' in args
    args = [a for a in args if a != '--build']
    arch = args[0] if args else os.environ.get('ARCH', 'aarch64')
    if arch not in ('aarch64', 'x86_64'):
        sys.exit('testmirror: ARCH is aarch64 or x86_64')
    out = os.environ.get('OUT', os.path.join(os.environ['HOME'], 'tessronos-lx-test-mirror-'
                                             + ('build-' if build else '') + arch))
    wanted = dev_pkgs() if build else WANT
    good = os.path.join(out, 'alpine', REL)

    idx = []
    for repo in REPOS:
        dest = os.path.join(good, repo, arch, 'APKINDEX.tar.gz')
        data = fetch('%s/%s/%s/%s/APKINDEX.tar.gz' % (MIRROR, REL, repo, arch), dest)
        ms = sig_check(data, arch, dest)
        for m, d in tar_entries(ms[1][2]):
            if m.name == 'APKINDEX':
                idx += index_parse(d.decode('utf-8'), repo)

    def find(name):
        same = [p for p in idx if p['P'] == name]
        if same:
            return max(same, key=lambda p: vkey(p['V']))
        best = None
        for p in idx:
            if any(dep_name(w) == name for w in p.get('p', '').split()):
                if best is None or int(p.get('k', '0')) > int(best.get('k', '0')):
                    best = p
        return best

    got, order = {}, []

    def want(name):
        p = find(name)
        if p is None:
            sys.exit('testmirror: no package is or provides %s' % name)
        if p['P'] in got:
            return
        got[p['P']] = p
        order.append(p)
        for w in p.get('D', '').split():
            if not w.startswith('!'):
                want(dep_name(w))

    for w in wanted:
        want(w)
    tars, done = {}, 0
    while done < len(order):
        for p in order[done:]:
            if p['P'] in tars:
                continue
            path = os.path.join(good, p['repo'], arch, '%s-%s.apk' % (p['P'], p['V']))
            data = fetch('%s/%s/%s/%s/%s-%s.apk' % (MIRROR, REL, p['repo'], arch, p['P'], p['V']), path)
            ms = members(data)
            if p.get('C', '')[:2] != 'Q1' or base64.b64decode(p['C'][2:]) != \
               hashlib.sha1(data[ms[1][0]:ms[1][0] + ms[1][1]]).digest():
                os.unlink(path)
                sys.exit('testmirror: %s is not the one the index names' % path)
            tars[p['P']] = list(tar_entries(ms[2][2]))
        top = len(order)
        libs = set()
        for q in order:
            for m, d in tars.get(q['P'], []):
                if m.name.startswith(('lib/', 'usr/lib/')):
                    libs.add(os.path.basename(m.name))
        for q in order[done:top]:
            for m, d in tars[q['P']]:
                for lib in elf_needed(d) if m.isfile() else []:
                    if lib.startswith('libc.musl-') or lib in libs:
                        continue
                    if find('so:' + lib) is not None:
                        want('so:' + lib)
        done = top

    # the copies that must be refused: one byte of the signed part, one of a package's files
    main_idx = os.path.join(good, 'main', arch, 'APKINDEX.tar.gz')
    data = bytearray(open(main_idx, 'rb').read())
    ms = members(bytes(data))
    data[ms[1][0] + ms[1][1] // 2] ^= 0x01
    bad = os.path.join(out, 'alpine-badidx', REL, 'main', arch, 'APKINDEX.tar.gz')
    os.makedirs(os.path.dirname(bad), exist_ok=True)
    open(bad, 'wb').write(bytes(data))
    g = got['git']
    src = os.path.join(good, g['repo'], arch, 'git-%s.apk' % g['V'])
    data = bytearray(open(src, 'rb').read())
    ms = members(bytes(data))
    data[ms[2][0] + ms[2][1] // 2] ^= 0x01
    bad = os.path.join(out, 'alpine-badapk', REL, g['repo'], arch, os.path.basename(src))
    os.makedirs(os.path.dirname(bad), exist_ok=True)
    open(bad, 'wb').write(bytes(data))
    sys.stderr.write('testmirror: %d packages for %s in %s\n' % (len(order), ' '.join(wanted), out))
    for p in order:
        print('%s-%s' % (p['P'], p['V']))


if __name__ == '__main__':
    main()
