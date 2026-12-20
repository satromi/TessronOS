#!/bin/bash
#
# selfdev-build.sh -- the build of TessronOS on TessronOS, under the
# person's own object (ktest lx, part lxdev; docs/design/12-development.md
# 12.2.3), and the same build on the build machine to compare with
#
# Copyright (C) 2026 satromi
# This software is distributed under the T-License 2.2.
#
#	bash selfdev-build.sh HOME [JOBS [TARGET]]
#
# On TessronOS it is run by bash of lxpkg with the credentials of an
# account made for the test (it reads one line first, given once they are
# set), HOME being the account's own object; the cross toolchain is the
# package of tools/toolchain/build_toolchain.sh installed at
# /aarch64-none-elf-gcc. On the build machine tools/lx/selfdev_test.sh ref
# runs it with REF=1 (nothing read first), BOOT the directory of the files,
# HOME a directory of its own and TS_TOOLCHAIN the same toolchain.
#
# The sources (BOOT/selfdev-src.tgz) are unpacked into HOME/src/TessronOS,
# the NetBSD stack built beforehand (BOOT/selfdev-rumpnet.o) put where the
# makefile looks for it, and make TARGET (default _QEMU_VIRT_) run through
# tools/mklock.sh with JOBS jobs (default 4). Then each object and the
# kernel without their debugging information (which holds the paths of
# the build) are summed into HOME/selfdev-sums.txt, "SHA-256  path", for
# comparing the two builds. Every line the test looks for starts with
# "selfdev: ".
#
[ "${REF:-0}" = 1 ] || read -r _
BOOT=${BOOT:-$(dirname "$0")}
export HOME=$1
JOBS=${2:-4}
TARGET=${3:-_QEMU_VIRT_}
export LANG=C.UTF-8
# __DATE__ and __TIME__ (the BUILD line of obsys.c) follow this, so the
# two builds give the same objects whenever they ran.
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1765670400}
[ "${REF:-0}" = 1 ] || export PATH=/aarch64-none-elf-gcc/bin:/lib/lxpkg/bin:/bin
say() { echo "selfdev: $*"; }
fail() { say "FAILED $*"; exit 1; }
now() { date +%s; }

cd "$HOME" || fail "no home $HOME"
SRC=$HOME/src/TessronOS
rm -rf "$HOME/src" "$HOME/tessronos-obj-ts" "$HOME/selfdev-sums.txt"
mkdir -p "$SRC" || fail "mkdir"
t0=$(now)
tar xzf "$BOOT/selfdev-src.tgz" -C "$SRC" || fail "untar"
mkdir -p "$HOME/tessronos-netbsd"
cp "$BOOT/selfdev-rumpnet.o" "$HOME/tessronos-netbsd/rumpnet.o" || fail "rumpnet.o"
touch "$HOME/tessronos-netbsd/rumpnet.o"	# newer than the sources it was built from
say "unpacked $(find "$SRC" -type f | wc -l) files in $(( $(now) - t0 )) s"

cd "$SRC/build_make" || fail "no build_make"
t0=$(now)
bash ../tools/mklock.sh build make -j"$JOBS" TARGET="$TARGET" BUILD_ID=self > "$HOME/selfdev-build.log" 2>&1
rc=$?
say "build rc $rc in $(( $(now) - t0 )) s, $(grep -c '^CC ' "$HOME/selfdev-build.log") compiled"
if [ $rc -ne 0 ]; then
	grep -v '^CC \|^AS ' "$HOME/selfdev-build.log" | grep -i -m 20 'error\|no such\|not found\|cannot\|denied' | sed 's/^/selfdev: log /'
	tail -15 "$HOME/selfdev-build.log" | sed 's/^/selfdev: tail /'
	exit 1
fi

# where common.mk puts the objects of this tree (OBJ_ROOT)
tree=$(printf '%s' "$SRC" | sed -e 's,^/,,' -e 's,^mnt/[a-zA-Z]/,,' -e 's,/,_,g')
OBJ=$HOME/tessronos-obj-ts/$tree/${TARGET}self
[ -d "$OBJ" ] || fail "no $OBJ"
case $TARGET in _X64_) OC=x86_64-elf-objcopy ;; *) OC=aarch64-none-elf-objcopy ;; esac
[ -n "${TS_TOOLCHAIN:-}" ] && OC=$TS_TOOLCHAIN/$OC
t0=$(now)
tmp=$HOME/selfdev-strip.o
{
	(cd "$OBJ" && find . -name '*.o' | LC_ALL=C sort) | while read -r f; do
		"$OC" --strip-debug "$OBJ/$f" "$tmp" && echo "$(sha256sum < "$tmp" | cut -c1-64)  ${f#./}"
	done
	"$OC" --strip-debug "$SRC/build_make/tessronosself.elf" "$tmp" \
		&& echo "$(sha256sum < "$tmp" | cut -c1-64)  tessronosself.elf"
} > "$HOME/selfdev-sums.txt"
rm -f "$tmp"
say "summed $(wc -l < "$HOME/selfdev-sums.txt") in $(( $(now) - t0 )) s, all $(sha256sum < "$HOME/selfdev-sums.txt" | cut -c1-16)"
say "build done"
