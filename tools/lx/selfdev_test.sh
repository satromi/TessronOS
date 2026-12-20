#!/bin/bash
#
# selfdev_test.sh -- the files of the test of the development on TessronOS
# (ktest lx, part lxdev; docs/design/12-development.md 12.2.3)
#
# Copyright (C) 2026 satromi
# This software is distributed under the T-License 2.2.
#
#	selfdev_test.sh prep [ARCH]	the files, into OUT
#	selfdev_test.sh ref		the same build on this machine, from the same
#					sources, its sums into OUT/ref-sums.txt
#	selfdev_test.sh cmp LOG		the sums the test said on the console (LOG)
#					compared with OUT/ref-sums.txt
#	selfdev_test.sh clean		OUT removed
#
# ARCH is the test machine's (x86_64, the default, or aarch64): the
# package of the aarch64-none-elf toolchain built to run there
# (tools/toolchain/build_toolchain.sh tpk). OUT may be set; by default
# $HOME/tessronos-selfdev-test. The test disk takes them on /boot:
#
#   make TARGET=_X64_ KTEST=1 KTONLY=lx,lxdev SELFDEV_TEST=$OUT \
#        LX_TEST_MIRROR=$HOME/tessronos-lx-test-mirror-build-x86_64 NET=user ... sdimg
#
# (tools/lx/testmirror.py --build x86_64 makes the mirror of the packages
# of tools/lx/devsetup.sh.) Files on /boot:
#
#	selfdev-bare.tar	a bare git repository of two commits
#	selfdev-src.tgz		the sources: what git tracks and the files it does not ignore
#	selfdev-rumpnet.o	the NetBSD stack of the kernel of QEMU virt, built here
#	selfdev-tc.tpk		the toolchain's package (a link to it)
#	selfdev-git.sh, selfdev-build.sh, devsetup.sh	what the test runs
#
set -euo pipefail

TOP=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${OUT:-$HOME/tessronos-selfdev-test}
XP=${TS_XPACK_PREFIX:-$HOME/.local/xPacks}
TC=$XP/tessron-aarch64-none-elf-gcc-15.2.0-1/bin
step=${1:-prep}

case $step in
prep)
	ARCH=${2:-x86_64}
	tpk=$XP/tpk/tessron-aarch64-none-elf-gcc-15.2.0-1-$ARCH.tpk
	[ -f "$tpk" ] || { echo "selfdev_test: no $tpk (build_toolchain.sh tpk)" >&2; exit 1; }
	[ -f "$HOME/tessronos-netbsd/rumpnet.o" ] || { echo "selfdev_test: no ~/tessronos-netbsd/rumpnet.o" >&2; exit 1; }
	rm -rf "$OUT"
	mkdir -p "$OUT"
	w=$(mktemp -d)
	git -C "$w" init -q -b main r
	echo hello > "$w/r/README"
	git -C "$w/r" add README
	git -C "$w/r" -c user.name=t -c user.email=t@example.invalid commit -q -m first
	echo two >> "$w/r/README"
	git -C "$w/r" -c user.name=t -c user.email=t@example.invalid commit -q -am second
	git clone -q --bare "$w/r" "$w/bare.git"
	tar -C "$w/bare.git" -cf "$OUT/selfdev-bare.tar" .
	rm -rf "$w"
	(cd "$TOP" && git ls-files -z --cached --others --exclude-standard) \
		| tar -C "$TOP" --null --ignore-failed-read -T - -czf "$OUT/selfdev-src.tgz" 2>/dev/null
	cp "$HOME/tessronos-netbsd/rumpnet.o" "$OUT/selfdev-rumpnet.o"
	ln -s "$tpk" "$OUT/selfdev-tc.tpk"
	cp "$TOP/tools/lx/selfdev-git.sh" "$TOP/tools/lx/selfdev-build.sh" "$TOP/tools/lx/devsetup.sh" "$OUT/"
	cp "$TOP/tools/sdwrite.py" "$OUT/selfdev-sdwrite.py"
	ls -lL "$OUT"
	;;
ref)
	rm -rf "$OUT/refhome"
	mkdir -p "$OUT/refhome"
	REF=1 BOOT=$OUT TS_TOOLCHAIN=$TC PATH=$TC:$PATH bash "$TOP/tools/lx/selfdev-build.sh" "$OUT/refhome" "${JOBS:-16}"
	cp "$OUT/refhome/selfdev-sums.txt" "$OUT/ref-sums.txt"
	rm -rf "$OUT/refhome"
	;;
cmp)
	log=${2:?selfdev_test.sh cmp LOG}
	tr -d '\r' < "$log" | sed -n 's/^lx: lxdev sum //p' > "$OUT/test-sums.txt"
	n=$(wc -l < "$OUT/test-sums.txt")
	if diff -q "$OUT/ref-sums.txt" "$OUT/test-sums.txt" >/dev/null; then
		echo "selfdev_test: the same, $n sums"
	else
		echo "selfdev_test: $(diff "$OUT/ref-sums.txt" "$OUT/test-sums.txt" | grep -c '^>') of $n differ:"
		diff "$OUT/ref-sums.txt" "$OUT/test-sums.txt" | head -40
		exit 1
	fi
	;;
clean)
	rm -rf "$OUT"
	;;
*)
	echo "usage: $0 prep [ARCH] | ref | cmp LOG | clean" >&2
	exit 2
	;;
esac
