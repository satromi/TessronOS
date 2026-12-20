#!/bin/bash
#
# testroot.sh -- Linux programs the tests of the Linux system calls run
#
# Copyright (C) 2026 satromi
# This software is distributed under the T-License 2.2.
#
# Fetches pinned packages of Alpine Linux (musl and BusyBox), checks each
# against its SHA-256, and keeps only the files the tests use under $OUT:
#
#	$OUT/bin/busybox.static		BusyBox linked statically with musl
#	$OUT/bin/busybox		BusyBox linked dynamically with musl
#	$OUT/lib/ld-musl-<arch>.so.1	the dynamic loader and C library of musl
#	$OUT/bin/bash			bash, dynamic with musl, readline and ncurses
#	$OUT/lib/libreadline.so.8	readline
#	$OUT/lib/libncursesw.so.6	ncurses
#	$OUT/bin/bun			Bun, the build for musl (its release on GitHub)
#	$OUT/lib/libstdc++.so.6		the C++ library Bun needs
#	$OUT/lib/libgcc_s.so.1		the unwinder Bun needs
#	$OUT/bin/git			git, dynamic with musl, PCRE2 and zlib
#	$OUT/lib/libpcre2-8.so.0	PCRE2
#	$OUT/lib/libz.so.1		zlib
#	$OUT/NOTICE-lx-testroot.txt	where each file comes from, and its licence
#
# The files go only into the disk image of the kernel tests (KTEST=1,
# build_make/posix.mk), never into an image made for release.
#
# Usage: testroot.sh [ARCH]	ARCH is aarch64 (the default) or x86_64.
#   OUT may be set; by default $HOME/tessronos-lx-test-$ARCH.
#
set -e

ARCH=${1:-${ARCH:-aarch64}}
OUT=${OUT:-$HOME/tessronos-lx-test-$ARCH}
REL=v3.21
BUN_VER=1.4.5
MIRROR=${ALPINE_MIRROR:-https://dl-cdn.alpinelinux.org/alpine}

case $ARCH in
aarch64)
	PKGS="busybox-static-1.37.0-r15:47e3f057ab7742f95245a61d9bd0908f67bcb5660777b9dbab03de1c8eb51b76
busybox-1.37.0-r15:2e68f256500e52f2a99b82d19a9499fa8bd8c4ef5621eeec0a575618811b9130
musl-1.2.5-r12:f37e73d41880bbc653b771c7d8962c8739bff773503f5155c14fab1bd7c4d52f
bash-5.2.37-r0:876b5e7c50bd13bd7537038c16d5598cfad249aba1cca1086a1f7e3e48b0440f
readline-8.2.13-r0:7dad49f83ecbcfa00c5c7df044a5566b928ac1995651cfff219e1df1c2b93871
libncursesw-6.5_p20241006-r3:c1a5a3a552ad4d44c94454555f38de71b151dc2d608ea2246d92b3bd845b7f3a
libstdc++-14.2.0-r4:93dded5af4e42ca59a2e981ffc5acc59c5d7110cec4adaeb15b84dc224526b63
libgcc-14.2.0-r4:7cfdc00f102d3b98fe563b31e7a59a7b7ab61850c1751915f34e419e83ef2653
git-2.47.3-r0:6449c9bd31b7e47221a54f68f6fddb4122351f65b9a1b371b737872ef5a1b68b
pcre2-10.43-r1:525f1b4c7560ef6561b0a43e6a160bcda368254c58595fa43eff672b01031be1
zlib-1.4-r0:05b5663e2559dcd4b0914b946e358f34830c6897ed73404cdfa958ea3b0d0b46
iproute2-ss-6.11.0-r0:212fb91f158d087ce6ce68a4aac5edc7c971b29fa457daee69703bfdc104a6cb
libcap2-2.78-r0:7ca70d1d6d2822b108efd9c5909be8d7ffa86031c9dea1c775dd19439d812f52
libmnl-1.0.5-r2:a746622c068d36803f62a208b9cd4480565b55a5e1290d475599f94822ae0c24
iproute2-minimal-6.11.0-r0:cf65976dd466016470c9173d99e291f44a1f64d6d6c55ddf12327c155e82d5a5
libelf-0.191-r0:43668a1f35dbebf7c2aad273e08ae35738f80dc4573b8329d5cf8f5db2bfa6b2
zstd-libs-1.6.0-r1:139aa97b7eb459a70f97f59ad7072b1cddd2ca607e4950d4f9b4b9c2f581a226"
	BUN=bun-linux-aarch64-musl:d655765d3a0c0fdf707e27c7aa1a4f2c84f1bbc1f759db7e6e3d3c5be414396c
	;;
x86_64)
	PKGS="busybox-static-1.37.0-r15:70b3e33622ef605102f3d0d589ff8bc3aa7f7b10438348f7e78b867225f5f92c
busybox-1.37.0-r15:67e1e173513bb4d066b8961c3c3c445822567a744d5ed3b3a2c1eb384077cd5c
musl-1.2.5-r12:abfcfe822d37bb6fa621d7d682e26eba95152c642dc5619b768b4e4a9789133e
bash-5.2.37-r0:0d58acbe43dd345a274a74e333f78af583b612229fc003dfb9fdee5dfc9149ff
readline-8.2.13-r0:fa4ff2347886f5516d021b9064a00259b29fc6e2608eac5588a339de244acf12
libncursesw-6.5_p20241006-r3:3919cf673e841d91865213799ccfd5f77a48f5f9f5402723167470295ee32a49
libstdc++-14.2.0-r4:5899f66390aba2ac908f0912fc62a49775830f523fa38fab406c1761821dfb07
libgcc-14.2.0-r4:8675867db77b5af11b88fd19186450333202d94cccd84a76a066dccd5b6e8cf1
git-2.47.3-r0:1d3696aaf8b7afdbd3fff8cf0954145ff79a9763a602aaa93d249482ef4114bc
pcre2-10.43-r1:1d00d2d746d81977271576965242222d1ae6b0d8a48166e1e4692ba95293550f
zlib-1.4-r0:a88ff332b239e7efa688a04832da72687fe3701a952b92c9422b3dc985a3c220
iproute2-ss-6.11.0-r0:2dd321b88e0509b41c308fa9481929b3073260c12e21b3b1d55bfe5d0bb1c302
libcap2-2.78-r0:a2160f94232206985c3656fe4108bb7b25cf56cfda83b8488791b225cc6e7ed1
libmnl-1.0.5-r2:0de58a7968c96825f7ad1205ae0d18dd4d96c37db9dca31fee4727f6b08bc308
iproute2-minimal-6.11.0-r0:3c40520dadc71fbaa1e977733ab2d62390b9bab4c984fa77257cd1d1499c5058
libelf-0.191-r0:6f98ef2df0544da22d910bc93fdb8eb50654ac822dd9d25f3a39ba8acde6c649
zstd-libs-1.6.0-r1:0e16941227acaa16f40c3cfa1a89ee5c9c8b765bff47d6b908e2d3f5379b70af"
	BUN=bun-linux-x64-musl-baseline:96fb94108eed872ff623ed39007d6b5699a83a5d0086fcfba84921c18145e3e6
	;;
*)
	echo "testroot.sh: ARCH is aarch64 or x86_64" >&2
	exit 1
	;;
esac

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$OUT"

for e in $PKGS; do
	p=${e%%:*}
	sum=${e#*:}
	curl -sfL -o "$TMP/$p.apk" "$MIRROR/$REL/main/$ARCH/$p.apk"
	echo "$sum  $TMP/$p.apk" | sha256sum -c --quiet -
	tar xzf "$TMP/$p.apk" -C "$TMP" --exclude='.*' 2>/dev/null || true
done

mkdir -p "$OUT/bin" "$OUT/lib"
cp "$TMP/bin/busybox.static" "$TMP/bin/busybox" "$OUT/bin/"
cp "$TMP/lib/ld-musl-$ARCH.so.1" "$OUT/lib/"
cp "$TMP/bin/bash" "$OUT/bin/"
cp -L "$TMP/usr/lib/libreadline.so.8" "$TMP/usr/lib/libncursesw.so.6" "$OUT/lib/"
cp -L "$TMP/usr/lib/libstdc++.so.6" "$TMP/usr/lib/libgcc_s.so.1" "$OUT/lib/"
# git alone: the commands the tests use are built into it (the helpers of
# libexec/git-core, the HTTP transport among them, are left out)
cp "$TMP/usr/bin/git" "$OUT/bin/"
cp -L "$TMP/usr/lib/libpcre2-8.so.0" "$TMP/usr/lib/libz.so.1" "$OUT/lib/"
# ss and ip of iproute2: the sockets as NETLINK_SOCK_DIAG shows them, and
# the addresses, links and routes read and changed through rtnetlink
cp "$TMP/sbin/ss" "$TMP/sbin/ip" "$OUT/bin/"
cp -L "$TMP/usr/lib/libcap.so.2" "$TMP/usr/lib/libmnl.so.0" "$OUT/lib/"
cp -L "$TMP/usr/lib/libelf.so.1" "$TMP/usr/lib/libzstd.so.1" "$OUT/lib/"

# Bun's release for musl: a zip holding the one executable
b=${BUN%%:*}
sum=${BUN#*:}
curl -sfL -o "$TMP/$b.zip" "https://github.com/oven-sh/bun/releases/download/bun-v$BUN_VER/$b.zip"
echo "$sum  $TMP/$b.zip" | sha256sum -c --quiet -
python3 -I -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extract(sys.argv[2], sys.argv[3])' \
	"$TMP/$b.zip" "$b/bun" "$TMP"
cp "$TMP/$b/bun" "$OUT/bin/bun"
chmod 755 "$OUT/bin/bun"

cat > "$OUT/NOTICE-lx-testroot.txt" <<EOF
Files of Alpine Linux $REL ($ARCH), unchanged, for the kernel tests only.

bin/busybox.static	busybox-static 1.37.0-r15	GPL-2.0-only
bin/busybox		busybox 1.37.0-r15		GPL-2.0-only
			source: https://busybox.net/downloads/busybox-1.37.0.tar.bz2
			and the patches of aports main/busybox at Alpine $REL
lib/ld-musl-$ARCH.so.1	musl 1.2.5-r12			MIT
			source: https://musl.libc.org/releases/musl-1.2.5.tar.gz
			and the patches of aports main/musl at Alpine $REL
bin/bash		bash 5.2.37-r0			GPL-3.0-or-later
			source: https://ftp.gnu.org/gnu/bash/bash-5.2.tar.gz with its
			patches to 5.2.37, and the patches of aports main/bash at Alpine $REL
lib/libreadline.so.8	readline 8.2.13-r0		GPL-3.0-or-later
			source: https://ftp.gnu.org/gnu/readline/readline-8.2.tar.gz with its
			patches to 8.2.13, and the patches of aports main/readline at Alpine $REL
lib/libncursesw.so.6	libncursesw 6.5_p20241006-r3	X11 (MIT-style)
			source: https://invisible-island.net/ncurses/ and the patches of
			aports main/ncurses at Alpine $REL
lib/libstdc++.so.6	libstdc++ 14.2.0-r4		GPL-3.0-or-later WITH GCC-exception-3.1
lib/libgcc_s.so.1	libgcc 14.2.0-r4		GPL-3.0-or-later WITH GCC-exception-3.1
			source: https://gcc.gnu.org/ (gcc 14.2.0) and the patches of
			aports main/gcc at Alpine $REL
bin/git			git 2.47.3-r0			GPL-2.0-only
			source: https://www.kernel.org/pub/software/scm/git/git-2.47.3.tar.xz
			and the patches of aports main/git at Alpine $REL
lib/libpcre2-8.so.0	pcre2 10.43-r1			BSD-3-Clause
			source: https://github.com/PCRE2Project/pcre2/releases (10.43)
			and the patches of aports main/pcre2 at Alpine $REL
lib/libz.so.1		zlib 1.4-r0			Zlib
			source: https://zlib.net/ (1.4) and the patches of
			aports main/zlib at Alpine $REL
bin/ss			iproute2-ss 6.11.0-r0		GPL-2.0-or-later
			source: https://www.kernel.org/pub/linux/utils/net/iproute2/iproute2-6.11.0.tar.xz
			and the patches of aports main/iproute2 at Alpine $REL
bin/ip			iproute2-minimal 6.11.0-r0	GPL-2.0-or-later
			source: as bin/ss
lib/libelf.so.1		libelf 0.191-r0			GPL-2.0-or-later OR LGPL-3.0-or-later
			source: https://sourceware.org/elfutils/ftp/0.191/elfutils-0.191.tar.bz2
			and the patches of aports main/elfutils at Alpine $REL
lib/libzstd.so.1	zstd-libs 1.6.0-r1		BSD-3-Clause OR GPL-2.0-or-later
			source: https://github.com/facebook/zstd/releases (1.6.0)
			and the patches of aports main/zstd at Alpine $REL
lib/libcap.so.2		libcap2 2.78-r0			BSD-3-Clause OR GPL-2.0-only
			source: https://www.kernel.org/pub/linux/libs/security/linux-privs/libcap2/libcap-2.78.tar.xz
			and the patches of aports main/libcap at Alpine $REL
lib/libmnl.so.0		libmnl 1.0.5-r2			LGPL-2.1-or-later
			source: https://www.netfilter.org/projects/libmnl/files/libmnl-1.0.5.tar.bz2
			and the patches of aports main/libmnl at Alpine $REL
bin/bun			Bun $BUN_VER ($b.zip)		MIT; the JavaScriptCore in it
			LGPL-2.0-or-later and others, as its LICENSE.md lists
			source: https://github.com/oven-sh/bun/tree/bun-v$BUN_VER
EOF
echo "testroot.sh: $OUT"
