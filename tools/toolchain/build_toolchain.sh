#!/usr/bin/env bash
#
# build_toolchain.sh -- the cross toolchains TessronOS is built with
#
# Copyright (C) 2026 satromi
# This software is distributed under the T-License 2.2.
#
# Toolchains, all from the same pinned and verified sources:
#
#   aarch64-none-elf    binutils 2.45.1, GCC 15.2.0 (C, C++), newlib 4.5.0, GDB 16.3
#   x86_64-elf          the same, with a -mno-red-zone multilib for the kernel
#   x86_64-w64-mingw32  binutils 2.45.1, GCC 15.2.0 (C), mingw-w64 v13.0.0 (the UEFI loader)
#   nasm                NASM 3.01 (the assembly of the browser's x64 codecs)
#
# Hosts:
#
#   the build machine (WSL, glibc x86_64)   $PREFIX/tessron-<name>-<ver>-<rev>, linked as $PREFIX/<name>
#   TessronOS's lx, static musl x86_64       $PREFIX/lx-x86_64/tessron-<name>-<ver>-<rev>
#   TessronOS's lx, static musl aarch64      $PREFIX/lx-aarch64/tessron-<name>-<ver>-<rev>
#
# The lx ones are Canadian crosses (build x86_64-pc-linux-gnu, host <arch>-linux-musl). Their
# compilers are built from the same sources, configuration and target libraries as the build
# machine's, so that both give the same objects: the target libraries (libgcc, newlib, libstdc++,
# mingw-w64) are not built again but copied from the build machine's toolchain, which must be
# there first. The musl cross compilers they need are built here too ("musl", into
# $PREFIX/tessron-<arch>-linux-musl-gcc-...). No root, no package of the system is installed.
# The build machine needs gcc, g++, make, bison, flex, m4, curl, gpg, xz, bzip2, file.
#
# Steps (the default: fetch aarch64 x86_64 gdb mingw test clean):
#
#   fetch       download the sources into $CACHE and check their signatures or hashes
#   aarch64     aarch64-none-elf for the build machine
#   x86_64      x86_64-elf for the build machine ("elf" is the old name of this step)
#   gdb         GDB of each target in $GDB_TARGETS (default "aarch64 x86_64") for the build machine
#   mingw       x86_64-w64-mingw32 for the build machine
#   nasm        NASM for the build machine
#   musl        the musl cross compilers of each host in $LX_HOSTS (default "x86_64 aarch64")
#   lx          for each host in $LX_HOSTS: aarch64-none-elf, x86_64-elf (each with GDB),
#               x86_64-w64-mingw32 and NASM ($LX_PARTS, default "aarch64 x86_64 mingw nasm")
#   tpk         one TessronOS package (.tpk) of each lx toolchain, into $TPK_OUT
#   lxtest      a package of a part of each lx compiler, which the QEMU test installs
#               (ktest lx, part lxtc), into $HOME/tessronos-tchain-test-<arch>
#   test        compile, link and check with the build machine's toolchains
#   clean       remove the work area
#
# Environment:
#   TS_XPACK_PREFIX    where the toolchains go (default ~/.local/xPacks)
#   TS_TC_SRC_CACHE    the downloaded sources, kept (default ~/.cache/tessronos-x64-src)
#   TS_TC_WORK         unpacked sources and build directories, removed by clean
#                      (default ~/tessronos-tc-work)
#   TS_TC_LOG          the logs (default $TS_TC_WORK/log)
#   TPK_OUT            where tpk writes (default $PREFIX/tpk)
#   JOBS               parallel jobs of make (default 8)
#   TS_TC_MIN_C_GB     the free space of C: below which the build stops (default 5)
#   TS_TC_LINK         1: point $PREFIX/<name> at the new build even when it names another
#                      toolchain (default: only when it is missing or names one of ours)
#
set -euo pipefail

BINUTILS_VER=2.45.1
GCC_VER=15.2.0
NEWLIB_VER=4.5.0.20241231
GDB_VER=16.3
MINGW_VER=13.0.0
NCURSES_VER=6.5
MUSL_VER=1.2.5
EXPAT_VER=2.7.3
# NASM publishes neither signatures nor a list of hashes. The release's git.id is the commit
# Chromium's DEPS pins for third_party/nasm (3.01, 19fd1bb4...), and the tarball's sources match
# that checkout's files (only Chromium's changes and its generated tables differ); its SHA-256 is
# pinned here.
NASM_VER=3.01
NASM_GITID=19fd1bb434f2fed19b0eb82b1b42c5608b601134
NASM_SHA256=b7324cbe86e767b65f26f467ed8b12ad80e124e3ccb89076855c98e43a9eddd4
PKG_REV=1

# Signing keys fetched from a key server, checked against these fingerprints
MINGW_FPR=CAF5641F74F7DFBA88AE205693BDB53CD4EBC740
EXPAT_FPR=3176EF7DB2367F1FCA4F306B1F9B0E909AF37285
MUSL_FPR=836489290BB6B70F99FFDA0556BCDB593020450F

PREFIX="${TS_XPACK_PREFIX:-$HOME/.local/xPacks}"
CACHE="${TS_TC_SRC_CACHE:-${TS_X64_SRC_CACHE:-$HOME/.cache/tessronos-x64-src}}"
WORK="${TS_TC_WORK:-${TS_X64_WORK:-$HOME/tessronos-tc-work}}"
LOG="${TS_TC_LOG:-$WORK/log}"
JOBS="${JOBS:-8}"
LX_HOSTS="${LX_HOSTS:-x86_64 aarch64}"
GDB_TARGETS="${GDB_TARGETS:-aarch64 x86_64}"
LX_PARTS="${LX_PARTS:-aarch64 x86_64 mingw nasm}"
TPK_OUT="${TPK_OUT:-$PREFIX/tpk}"
# the source tree (TS_TC_TOP when the script is run from a copy of it)
TOP="${TS_TC_TOP:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)}"

SRC="$WORK/src"
BLD="$WORK/build"
BUILD_TRIPLE=x86_64-pc-linux-gnu
MGW_TARGET=x86_64-w64-mingw32

GNU=https://ftp.gnu.org/gnu
GCC_INFRA=https://gcc.gnu.org/pub/gcc/infrastructure
NEWLIB_URL=https://sourceware.org/pub/newlib
MINGW_URL=https://downloads.sourceforge.net/project/mingw-w64/mingw-w64/mingw-w64-release
NASM_URL=https://www.nasm.us/pub/nasm/releasebuilds
MUSL_URL=https://musl.libc.org/releases
EXPAT_URL=https://github.com/libexpat/libexpat/releases/download/R_${EXPAT_VER//./_}
KEYSERVER="https://keyserver.ubuntu.com/pks/lookup?op=get&options=mr&search=0x"

say() { printf '== [%s] %s\n' "$(date +%H:%M:%S)" "$*"; }
die() { echo "error: $*" >&2; exit 1; }

# Runs "$@", telling and recording how long it took
timed() {
	local name="$1"; shift
	local t0=$SECONDS rc=0
	say "$name: start"
	"$@" || rc=$?
	[ "$rc" -eq 0 ] || { say "$name: failed (rc=$rc)"; return "$rc"; }
	local dt=$((SECONDS - t0))
	say "$name: done (${dt}s)"
	mkdir -p "$LOG"
	echo "$(date '+%F %T') $name ${dt}s" >> "$LOG/times.txt"
}

# Stops when the disks run short: C: (where WSL's virtual disk is) below $TS_TC_MIN_C_GB
# (default 5GB), WSL's below 10GB
check_space() {
	local avail min="${TS_TC_MIN_C_GB:-5}"
	if [ -d /mnt/c ]; then
		avail=$(df -Pk /mnt/c | awk 'NR==2{print $4}')
		[ "$avail" -ge $((min * 1024 * 1024)) ] || die "C: free space below ${min}GB ($((avail / 1024))MB)"
	fi
	avail=$(df -Pk "$HOME" | awk 'NR==2{print $4}')
	[ "$avail" -ge $((10 * 1024 * 1024)) ] || die "WSL free space below 10GB"
}

# ---------------------------------------------------------------- hosts

# set_host "" (the build machine) or set_host x86_64|aarch64 (TessronOS's lx, static musl).
# Sets HID (the name of its build directories), HTRIPLE (empty for the build machine), HDIR (where
# its toolchains go), HLIB (its gmp, mpfr, ... ) and HCONF (the --build/--host of configure).
set_host() {
	HARCH="$1"
	if [ -z "$HARCH" ]; then
		HID=build HTRIPLE= HDIR="$PREFIX" HLIB="$WORK/hostlib-build"
		HCONF=() ZLIB_OPT=(--with-system-zlib)
	else
		HID="lx-$HARCH" HTRIPLE="$HARCH-linux-musl" HDIR="$PREFIX/lx-$HARCH" HLIB="$WORK/hostlib-lx-$HARCH"
		HCONF=(--build=$BUILD_TRIPLE --host="$HTRIPLE")
		# zlib of the sources, as the host has none
		ZLIB_OPT=()
		local mc="$PREFIX/$HTRIPLE-gcc/bin"
		[ -x "$mc/$HTRIPLE-gcc" ] || die "no $HTRIPLE-gcc: run the musl step first"
		case ":$PATH:" in *":$mc:"*) ;; *) PATH="$mc:$PATH" ;; esac
	fi
	mkdir -p "$HDIR"
}

# Runs "$@" in a subshell with the host's compilers (static, no debug information) in the environment
with_host() {
	(
		if [ -n "$HTRIPLE" ]; then
			export CC="$HTRIPLE-gcc" CXX="$HTRIPLE-g++" AR="$HTRIPLE-ar" RANLIB="$HTRIPLE-ranlib"
			export NM="$HTRIPLE-nm" STRIP="$HTRIPLE-strip" OBJDUMP="$HTRIPLE-objdump"
			export CFLAGS="${CFLAGS:--O2}" CXXFLAGS="${CXXFLAGS:--O2}" LDFLAGS="${LDFLAGS:--static}"
			export CC_FOR_BUILD=gcc CXX_FOR_BUILD=g++ BUILD_CC=gcc
		fi
		"$@"
	)
}

# autotools NAME CONFIGURE ARGS...: configure in a new build directory, make, make install.
# MK_ALL and MK_INSTALL (as variables of the call) name other targets of make.
autotools() {
	local name="$1" conf="$2"; shift 2
	local b="$BLD/$HID-$name" l="$LOG/$HID-$name"
	rm -rf "$b"; mkdir -p "$b" "$LOG"
	with_host _autotools "$b" "$l" "$conf" "$@" || die "$HID $name failed (see $l-*.log)"
}
_autotools() {
	local b="$1" l="$2" conf="$3"; shift 3
	cd "$b" && "$conf" "$@" > "$l-configure.log" 2>&1 \
		&& make -j"$JOBS" ${MK_ALL:-} MAKEINFO=true > "$l-make.log" 2>&1 \
		&& make ${MK_INSTALL:-install} MAKEINFO=true > "$l-install.log" 2>&1
}

# ---------------------------------------------------------------- fetch

fetch() {
	# $1 = URL, $2 = the name it is kept by (default the end of the URL)
	local url="$1" name="${2:-${1##*/}}"
	if [ ! -s "$CACHE/$name" ]; then
		say "download $url"
		curl -fsSL --retry 3 -o "$CACHE/$name.part" "$url"
		mv "$CACHE/$name.part" "$CACHE/$name"
	fi
}

gpg_verify() {
	# $1 = tarball, $2 = signature, $3 = keyring
	gpgv --keyring "$3" "$CACHE/$2" "$CACHE/$1" 2>&1 | sed 's/^/   /'
	gpgv --keyring "$3" "$CACHE/$2" "$CACHE/$1" >/dev/null 2>&1 || die "signature check failed: $1"
}

# A keyring of one key: $1 = fingerprint, $2 = the keyring's name, $3 = where the key is (default the key server)
signer_key() {
	local fpr="$1" name="$2" url="${3:-$KEYSERVER$1}"
	[ -s "$CACHE/$name.gpg" ] && return 0
	curl -fsSL "$url" -o "$CACHE/$name.asc"
	local kh; kh=$(mktemp -d)
	gpg --homedir "$kh" --batch --quiet --import "$CACHE/$name.asc"
	gpg --homedir "$kh" --batch --with-colons --fingerprint | grep -q "^fpr:::::::::$fpr:" \
		|| { rm -rf "$kh"; die "$name key fingerprint mismatch"; }
	gpg --homedir "$kh" --batch --export "$fpr" > "$CACHE/$name.gpg"
	rm -rf "$kh"
}

step_fetch() {
	mkdir -p "$CACHE"
	fetch "$GNU/gnu-keyring.gpg"
	local f
	for f in "binutils/binutils-$BINUTILS_VER.tar.xz" "gcc/gcc-$GCC_VER/gcc-$GCC_VER.tar.xz" \
	         "gdb/gdb-$GDB_VER.tar.xz" "ncurses/ncurses-$NCURSES_VER.tar.gz"; do
		fetch "$GNU/$f"
		fetch "$GNU/$f.sig"
	done
	fetch "$NEWLIB_URL/newlib-$NEWLIB_VER.tar.gz"
	fetch "$NEWLIB_URL/sha512.sum" "newlib-sha512.sum"
	fetch "$MINGW_URL/mingw-w64-v$MINGW_VER.tar.bz2"
	fetch "$MINGW_URL/mingw-w64-v$MINGW_VER.tar.bz2.sig"
	fetch "$MUSL_URL/musl-$MUSL_VER.tar.gz"
	fetch "$MUSL_URL/musl-$MUSL_VER.tar.gz.asc"
	fetch "$EXPAT_URL/expat-$EXPAT_VER.tar.xz"
	fetch "$EXPAT_URL/expat-$EXPAT_VER.tar.xz.asc"

	say "verify GNU signatures"
	gpgv --version >/dev/null
	for f in "binutils-$BINUTILS_VER.tar.xz" "gcc-$GCC_VER.tar.xz" "gdb-$GDB_VER.tar.xz" "ncurses-$NCURSES_VER.tar.gz"; do
		gpg_verify "$f" "$f.sig" "$CACHE/gnu-keyring.gpg"
	done

	say "verify newlib sha512"
	(cd "$CACHE" && grep " newlib-$NEWLIB_VER.tar.gz\$" newlib-sha512.sum | sha512sum -c -) || die "newlib sha512 mismatch"

	say "verify mingw-w64, musl and expat signatures"
	signer_key "$MINGW_FPR" mingw-w64-signer
	gpg_verify "mingw-w64-v$MINGW_VER.tar.bz2" "mingw-w64-v$MINGW_VER.tar.bz2.sig" "$CACHE/mingw-w64-signer.gpg"
	signer_key "$MUSL_FPR" musl-signer "$MUSL_URL/../musl.pub"
	gpg_verify "musl-$MUSL_VER.tar.gz" "musl-$MUSL_VER.tar.gz.asc" "$CACHE/musl-signer.gpg"
	signer_key "$EXPAT_FPR" expat-signer
	gpg_verify "expat-$EXPAT_VER.tar.xz" "expat-$EXPAT_VER.tar.xz.asc" "$CACHE/expat-signer.gpg"

	# GCC's prerequisites are checked against the sha512 list of the GCC sources whose signature was checked
	local kd; kd=$(mktemp -d)
	tar -xJf "$CACHE/gcc-$GCC_VER.tar.xz" -C "$kd" "gcc-$GCC_VER/contrib/download_prerequisites" "gcc-$GCC_VER/contrib/prerequisites.sha512"
	local dp="$kd/gcc-$GCC_VER/contrib/download_prerequisites"
	local gmp mpfr mpc isl
	gmp=$(sed -n 's/^gmp=.\(gmp-[0-9.]*\.tar\.[a-z0-9]*\).*/\1/p' "$dp")
	mpfr=$(sed -n 's/^mpfr=.\(mpfr-[0-9.]*\.tar\.[a-z0-9]*\).*/\1/p' "$dp")
	mpc=$(sed -n 's/^mpc=.\(mpc-[0-9.]*\.tar\.[a-z0-9]*\).*/\1/p' "$dp")
	isl=$(sed -n 's/^isl=.\(isl-[0-9.]*\.tar\.[a-z0-9]*\).*/\1/p' "$dp")
	[ -n "$gmp" ] && [ -n "$mpfr" ] && [ -n "$mpc" ] && [ -n "$isl" ] || { rm -rf "$kd"; die "cannot parse download_prerequisites"; }
	for f in "$gmp" "$mpfr" "$mpc" "$isl"; do fetch "$GCC_INFRA/$f"; done
	(cd "$CACHE" && grep -E " ($gmp|$mpfr|$mpc|$isl)\$" "$kd/gcc-$GCC_VER/contrib/prerequisites.sha512" | sha512sum -c -) || { rm -rf "$kd"; die "prerequisite sha512 mismatch"; }
	printf '%s\n' "$gmp" "$mpfr" "$mpc" "$isl" > "$CACHE/prerequisites.list"
	rm -rf "$kd"

	fetch "$NASM_URL/$NASM_VER/nasm-$NASM_VER.tar.xz"
	fetch "$NASM_URL/$NASM_VER/git.id" "nasm-$NASM_VER.git.id"
	say "verify nasm sha256 and git id"
	echo "$NASM_SHA256  $CACHE/nasm-$NASM_VER.tar.xz" | sha256sum -c - || die "nasm sha256 mismatch"
	[ "$(tr -d ' \n' < "$CACHE/nasm-$NASM_VER.git.id")" = "$NASM_GITID" ] || die "nasm git id mismatch"
}

# Unpacks a tarball into a new empty directory of $SRC, once. $1 = tarball, $2 = the directory's name
unpack() {
	local tb="$1" name="$2"
	[ -f "$SRC/$name/.unpacked" ] && return 0
	rm -rf "${SRC:?}/$name"
	mkdir -p "$SRC/$name"
	tar -xf "$CACHE/$tb" -C "$SRC/$name" --strip-components=1 --no-same-owner
	touch "$SRC/$name/.unpacked"
}

unpack_all() {
	unpack "binutils-$BINUTILS_VER.tar.xz" binutils
	unpack "gcc-$GCC_VER.tar.xz" gcc
	patch_gcc_multilib
	unpack "newlib-$NEWLIB_VER.tar.gz" newlib
	unpack "gdb-$GDB_VER.tar.xz" gdb
}

# ---------------------------------------------------------------- hostlibs

# gmp, mpfr, mpc, isl, ncurses and expat as static libraries of the host (GCC and GDB use them)
hostlibs() {
	[ -f "$HLIB/.done" ] && return 0
	local gmp mpfr mpc isl
	{ read -r gmp; read -r mpfr; read -r mpc; read -r isl; } < "$CACHE/prerequisites.list"
	unpack "$gmp" gmp
	unpack "$mpfr" mpfr
	unpack "$mpc" mpc
	unpack "$isl" isl
	unpack "ncurses-$NCURSES_VER.tar.gz" ncurses
	unpack "expat-$EXPAT_VER.tar.xz" expat
	local common=(--prefix="$HLIB" --disable-shared --enable-static "${HCONF[@]}")
	# GCC 15 defaults to C23, whose rules gmp's configure tests (old-style definitions) break
	[ -n "$HTRIPLE" ] && local -x CFLAGS="-O2 -std=gnu17"
	autotools gmp  "$SRC/gmp/configure"  "${common[@]}" --enable-cxx
	autotools mpfr "$SRC/mpfr/configure" "${common[@]}" --with-gmp="$HLIB"
	autotools mpc  "$SRC/mpc/configure"  "${common[@]}" --with-gmp="$HLIB" --with-mpfr="$HLIB"
	autotools isl  "$SRC/isl/configure"  "${common[@]}" --with-gmp-prefix="$HLIB"
	autotools ncurses "$SRC/ncurses/configure" "${common[@]}" --enable-widec --without-cxx --without-cxx-binding \
		--without-ada --without-progs --without-tests --without-manpages --disable-db-install --disable-stripping \
		--with-default-terminfo-dir=/usr/share/terminfo \
		--with-terminfo-dirs=/etc/terminfo:/lib/terminfo:/usr/share/terminfo
	autotools expat "$SRC/expat/configure" "${common[@]}" --without-docbook --without-examples --without-tests --without-xmlwf
	touch "$HLIB/.done"
}

# ---------------------------------------------------------------- ELF targets

# Adds to x86_64-elf a set of libgcc, newlib and libstdc++ built with -mno-red-zone (the default
# set is for programs). The target libraries are all built with -fPIC, so they link into a kernel
# of -mcmodel=kernel (the top 2GB) or -mcmodel=large wherever it is placed.
patch_gcc_multilib() {
	local g="$SRC/gcc"
	cat > "$g/gcc/config/i386/t-x86_64-elf" <<'EOF2'
MULTILIB_OPTIONS  = mno-red-zone
MULTILIB_DIRNAMES = no-red-zone
EOF2
	# x86_64-*-fuchsia* uses the same name, so the line right after the x86_64-*-elf* case is checked
	if ! grep -A1 '^x86_64-\*-elf\*)$' "$g/gcc/config.gcc" | grep -q 'i386/t-x86_64-elf'; then
		sed -i '/^x86_64-\*-elf\*)$/a\	tmake_file="${tmake_file} i386/t-x86_64-elf"' "$g/gcc/config.gcc"
	fi
	grep -A1 '^x86_64-\*-elf\*)$' "$g/gcc/config.gcc" | grep -q 'i386/t-x86_64-elf' || die "failed to patch config.gcc"
}

# Sets T (the target), TD (where it goes on the current host), AD (where it is on the build
# machine), TFLAGS (the flags of its target libraries), MULTI (the multilib sets expected),
# BU_EXTRA (binutils' options) and GCC_CONF (GCC's options) of an ELF target, aarch64 or x86_64
# $PREFIX/<name> is what the build of TessronOS uses. Leave a link to another toolchain (one a
# build in progress may depend on) alone unless TS_TC_LINK=1 asks for the switch.
set_link() {
	local to="$1" link="$2" cur
	cur=$(readlink "$link" 2>/dev/null || true)
	if [ -e "$link" ] && [ ! -L "$link" ]; then
		say "$link is not a link, left as it is"
		return 0
	fi
	case "${cur##*/}:${TS_TC_LINK:-}" in
	:* | tessron-*:* | *:1) ln -sfn "$to" "$link" ;;
	*) say "$link still names $cur (TS_TC_LINK=1 switches it to $to)" ;;
	esac
}

set_target() {
	case "$1" in
	aarch64)
		T=aarch64-none-elf
		# The sets of options of the target and of newlib are those of the earlier toolchain
		# (Arm's GNU toolchain): one multilib set, newlib's libgloss (crt0, rdimon, nosys) and
		# libssp, target libraries without debug information
		TFLAGS="-g -O2 -ffunction-sections -fdata-sections"
		MULTI=1 BU_EXTRA=() TSTRIP=1
		GCC_EXTRA=(--disable-libatomic)
		;;
	x86_64)
		T=x86_64-elf
		TFLAGS="-g -O2 -fPIC -ffunction-sections -fdata-sections"
		MULTI=2 BU_EXTRA=(--enable-targets=x86_64-elf,i386-elf,x86_64-pep) TSTRIP=0
		GCC_EXTRA=(--disable-libatomic --disable-libgomp --disable-libitm --disable-libquadmath
		           --disable-libsanitizer --disable-libvtv --disable-libssp)
		;;
	*) die "unknown target $1" ;;
	esac
	TNAME="tessron-$T-gcc-$GCC_VER-$PKG_REV"
	TD="$HDIR/$TNAME"
	AD="$PREFIX/$TNAME"
	PKGVERSION="TessronOS $1 GCC ${GCC_VER}-${PKG_REV}"
	GCC_CONF=(
		--prefix="$TD" --target="$T" "${HCONF[@]}"
		--with-sysroot="$TD/$T" --with-native-system-header-dir=/include
		--with-pkgversion="$PKGVERSION"
		--enable-languages=c,c++ --enable-multilib
		--with-newlib --with-headers=yes --with-gnu-as --with-gnu-ld
		--disable-nls --disable-shared --disable-threads --disable-tls
		--enable-checking=release "${ZLIB_OPT[@]}" "${GCC_EXTRA[@]}"
		--with-gmp="$HLIB" --with-mpfr="$HLIB" --with-mpc="$HLIB" --with-isl="$HLIB"
	)
	# a static host cannot load plugins
	[ -n "$HTRIPLE" ] && GCC_CONF+=(--disable-plugin)
	return 0
}

elf_binutils() {
	local plug=()
	[ -n "$HTRIPLE" ] && plug=(--disable-plugins)
	autotools "$T-binutils" "$SRC/binutils/configure" \
		--prefix="$TD" --target="$T" "${HCONF[@]}" --with-sysroot="$TD/$T" \
		--with-pkgversion="$PKGVERSION" --disable-nls --disable-werror --disable-gdb --disable-gdbserver \
		--disable-sim --disable-libdecnumber --disable-readline --disable-gprofng "${ZLIB_OPT[@]}" "${plug[@]}" \
		--enable-deterministic-archives "${BU_EXTRA[@]}"
}

# An ELF target for the build machine: binutils, GCC without newlib (the compiler and libgcc),
# newlib, then GCC again for libstdc++
step_elf_native() {
	set_host ""
	hostlibs
	set_target "$1"
	check_space
	rm -rf "$TD"
	mkdir -p "$TD"
	export PATH="$TD/bin:$PATH"
	unpack_all

	timed "$T-binutils" elf_binutils
	check_space

	mkdir -p "$TD/$T/include"
	cp -a "$SRC/newlib/newlib/libc/include/." "$TD/$T/include/"
	local b="$BLD/$HID-$T-gcc"
	rm -rf "$b"; mkdir -p "$b"
	timed "$T-gcc1" bash -c "cd '$b' && \
		CFLAGS_FOR_TARGET='$TFLAGS' CXXFLAGS_FOR_TARGET='$TFLAGS' \
		'$SRC/gcc/configure' $(printf "'%s' " "${GCC_CONF[@]}") > '$LOG/$HID-$T-gcc-configure.log' 2>&1 \
		&& make -j$JOBS all-gcc all-target-libgcc MAKEINFO=true > '$LOG/$HID-$T-gcc1-make.log' 2>&1 \
		&& make install-gcc install-target-libgcc MAKEINFO=true > '$LOG/$HID-$T-gcc1-install.log' 2>&1" \
		|| die "$T gcc stage 1 failed"
	[ "$("$TD/bin/$T-gcc" -print-multi-lib | wc -l)" -eq "$MULTI" ] || die "$T: multilib set is not as expected"
	check_space

	# newlib with the same features (the same newlib.h) on both targets
	rm -rf "$TD/$T/include"
	CFLAGS_FOR_TARGET="$TFLAGS" timed "$T-newlib" autotools "$T-newlib" "$SRC/newlib/configure" \
		--prefix="$TD" --target="$T" \
		--enable-newlib-io-long-long --enable-newlib-io-c99-formats --enable-newlib-register-fini \
		--enable-newlib-retargetable-locking --enable-newlib-mb --disable-newlib-supplied-syscalls --disable-nls
	check_space

	timed "$T-gcc2" bash -c "cd '$b' && make -j$JOBS MAKEINFO=true > '$LOG/$HID-$T-gcc2-make.log' 2>&1 \
		&& make install MAKEINFO=true > '$LOG/$HID-$T-gcc2-install.log' 2>&1" || die "$T gcc stage 2 failed"

	[ "$TSTRIP" = 1 ] && strip_target_libs
	# libtool's records of the static libraries name the build directory and are not used
	find "$TD" -name '*.la' -delete
	strip_host "$TD"
	set_link "$TD" "$PREFIX/$T-gcc"
	write_info "$TD" "$T" "${GCC_CONF[*]}"
	{ echo "newlib: $NEWLIB_VER"; echo "target library flags: $TFLAGS"; } >> "$TD/BUILD-INFO.txt"
	rm -rf "$b" "$BLD/$HID-$T-binutils" "$BLD/$HID-$T-newlib"
}

# The debug information of the target libraries is taken out (their code is not changed)
strip_target_libs() {
	local f
	while IFS= read -r -d '' f; do
		"$TD/bin/$T-objcopy" --strip-debug --enable-deterministic-archives "$f"
	done < <(find "$TD/$T/lib" "$TD/lib/gcc/$T" -type f \( -name '*.a' -o -name '*.o' \) -print0)
}

# GDB of an ELF target on the current host
elf_gdb() {
	local py=(--without-python)
	if [ -z "$HTRIPLE" ] && command -v python3-config >/dev/null 2>&1 && python3-config --ldflags --embed >/dev/null 2>&1; then
		py=(--with-python=/usr/bin/python3)
	fi
	CFLAGS="-O2 -I$HLIB/include -I$HLIB/include/ncursesw" CXXFLAGS="-O2 -I$HLIB/include -I$HLIB/include/ncursesw" \
	LDFLAGS="-L$HLIB/lib${HTRIPLE:+ -static}" \
	MK_ALL=all-gdb MK_INSTALL=install-gdb autotools "$T-gdb" "$SRC/gdb/configure" \
		--prefix="$TD" --target="$T" "${HCONF[@]}" --with-pkgversion="$PKGVERSION" \
		--disable-nls --disable-werror --disable-sim --disable-binutils --disable-ld --disable-gas \
		--disable-gprof --disable-gprofng "${ZLIB_OPT[@]}" --with-expat --with-libexpat-prefix="$HLIB" \
		--with-gmp="$HLIB" --with-mpfr="$HLIB" --enable-tui "${py[@]}"
	rm -rf "$BLD/$HID-$T-gdb"
	echo "gdb: $GDB_VER (${py[*]})" >> "$TD/BUILD-INFO.txt"
}

step_gdb() {
	set_host ""
	hostlibs
	unpack_all
	local a
	for a in $GDB_TARGETS; do
		set_target "$a"
		[ -x "$TD/bin/$T-gcc" ] || die "no $TD: build $a first"
		timed "$HID-$T-gdb" elf_gdb
		strip_host "$TD"
	done
}

# ---------------------------------------------------------------- mingw

step_mingw() {
	set_host ""
	hostlibs
	check_space
	local D="$PREFIX/tessron-$MGW_TARGET-gcc-$GCC_VER-$PKG_REV"
	rm -rf "$D"
	mkdir -p "$D"
	export PATH="$D/bin:$PATH"
	unpack_all
	unpack "mingw-w64-v$MINGW_VER.tar.bz2" mingw-w64
	PKGVERSION="TessronOS x86_64 GCC ${GCC_VER}-${PKG_REV}"

	timed mgw-binutils autotools mgw-binutils "$SRC/binutils/configure" \
		--prefix="$D" --target=$MGW_TARGET --with-sysroot="$D" \
		--with-pkgversion="$PKGVERSION" --disable-nls --disable-werror --disable-gdb --disable-gdbserver \
		--disable-sim --disable-libdecnumber --disable-readline --disable-gprofng --disable-multilib \
		--with-system-zlib --enable-deterministic-archives
	timed mgw-headers autotools mgw-headers "$SRC/mingw-w64/mingw-w64-headers/configure" \
		--prefix="$D/$MGW_TARGET" --host=$MGW_TARGET
	ln -sfn "$MGW_TARGET" "$D/mingw"

	mgw_gcc_conf "$D"
	local b="$BLD/$HID-mgw-gcc"
	rm -rf "$b"; mkdir -p "$b"
	timed mgw-gcc1 bash -c "cd '$b' && '$SRC/gcc/configure' $(printf "'%s' " "${MGW_CONF[@]}") \
		> '$LOG/$HID-mgw-gcc-configure.log' 2>&1 \
		&& make -j$JOBS all-gcc MAKEINFO=true > '$LOG/$HID-mgw-gcc1-make.log' 2>&1 \
		&& make install-gcc MAKEINFO=true > '$LOG/$HID-mgw-gcc1-install.log' 2>&1" || die "mgw-gcc stage 1 failed"

	timed mgw-crt autotools mgw-crt "$SRC/mingw-w64/mingw-w64-crt/configure" \
		--prefix="$D/$MGW_TARGET" --host=$MGW_TARGET --with-sysroot="$D" --enable-lib64 --disable-lib32

	timed mgw-gcc2 bash -c "cd '$b' && make -j$JOBS MAKEINFO=true > '$LOG/$HID-mgw-gcc2-make.log' 2>&1 \
		&& make install MAKEINFO=true > '$LOG/$HID-mgw-gcc2-install.log' 2>&1" || die "mgw-gcc stage 2 failed"

	find "$D" -name '*.la' -delete
	strip_host "$D"
	set_link "$D" "$PREFIX/$MGW_TARGET-gcc"
	write_info "$D" "$MGW_TARGET" "${MGW_CONF[*]}"
	echo "mingw-w64: $MINGW_VER" >> "$D/BUILD-INFO.txt"
	rm -rf "$b" "$BLD/$HID-mgw-binutils" "$BLD/$HID-mgw-headers" "$BLD/$HID-mgw-crt"
}

mgw_gcc_conf() {
	MGW_CONF=(
		--prefix="$1" --target=$MGW_TARGET "${HCONF[@]}" --with-sysroot="$1"
		--with-pkgversion="$PKGVERSION"
		--enable-languages=c --disable-multilib --disable-nls --disable-shared
		--disable-threads --disable-libgomp --disable-libssp --disable-libquadmath
		--disable-libatomic --disable-libvtv --disable-win32-registry
		--enable-checking=release "${ZLIB_OPT[@]}"
		--with-gmp="$HLIB" --with-mpfr="$HLIB" --with-mpc="$HLIB" --with-isl="$HLIB"
	)
	[ -n "$HTRIPLE" ] && MGW_CONF+=(--disable-plugin)
	return 0
}

# ---------------------------------------------------------------- nasm

nasm_build() {
	local D="$HDIR/tessron-nasm-$NASM_VER-$PKG_REV"
	rm -rf "$D"
	unpack "nasm-$NASM_VER.tar.xz" nasm
	# musl's <stdbool.h> defines bool as a macro even in C23, where NASM's compiler.h then
	# typedefs the keyword; keep configure from picking -std=c23 so it settles on c17
	local std=()
	[ -n "$HTRIPLE" ] && std=(pa_cv_CFLAGS__std_c23=no)
	autotools nasm "$SRC/nasm/configure" --prefix="$D" "${HCONF[@]}" "${std[@]}"
	host_strip_files "$D/bin/nasm" "$D/bin/ndisasm"
	{
		echo "TessronOS nasm, built $(date '+%Y-%m-%d %H:%M') on $(uname -sr), host ${HTRIPLE:-$BUILD_TRIPLE}"
		echo "nasm: $NASM_VER (git $NASM_GITID, sha256 $NASM_SHA256)"
	} > "$D/BUILD-INFO.txt"
	[ -z "$HTRIPLE" ] && { set_link "$D" "$PREFIX/nasm"; "$PREFIX/nasm/bin/nasm" -v | sed 's/^/   /'; }
	rm -rf "$BLD/$HID-nasm"
}

step_nasm() {
	check_space
	set_host ""
	timed "$HID-nasm" nasm_build
}

# ---------------------------------------------------------------- musl cross compilers

# <arch>-linux-musl: binutils, GCC (the compiler and libgcc), musl, then GCC again for libstdc++.
# Static only: the lx toolchains are linked statically, so that TessronOS needs no musl of its own
# for them.
musl_cross() {
	local a="$1" MT="$1-linux-musl"
	local D="$PREFIX/tessron-$MT-gcc-$GCC_VER-$PKG_REV"
	rm -rf "$D"; mkdir -p "$D"
	export PATH="$D/bin:$PATH"
	unpack "musl-$MUSL_VER.tar.gz" musl
	PKGVERSION="TessronOS musl GCC ${GCC_VER}-${PKG_REV}"

	timed "$MT-binutils" autotools "$MT-binutils" "$SRC/binutils/configure" \
		--prefix="$D" --target="$MT" --with-sysroot="$D/$MT" --with-pkgversion="$PKGVERSION" \
		--disable-nls --disable-werror --disable-multilib --disable-gdb --disable-gdbserver --disable-sim \
		--disable-gprofng --with-system-zlib --enable-deterministic-archives

	# musl's headers need no compiler
	make -C "$SRC/musl" ARCH="$a" prefix=/usr DESTDIR="$D/$MT" install-headers > "$LOG/$MT-headers.log" 2>&1 \
		|| die "$MT headers failed"

	local conf=(
		--prefix="$D" --target="$MT" --with-sysroot="$D/$MT" --with-build-sysroot="$D/$MT"
		--with-pkgversion="$PKGVERSION" --enable-languages=c,c++ --disable-multilib --disable-nls --disable-shared --disable-bootstrap
		--disable-libsanitizer --disable-libssp --disable-libgomp --disable-libitm --disable-libquadmath
		--disable-libvtv --disable-libatomic --enable-tls --enable-checking=release --with-system-zlib
		--with-gmp="$HLIB" --with-mpfr="$HLIB" --with-mpc="$HLIB" --with-isl="$HLIB"
	)
	local b="$BLD/$HID-$MT-gcc"
	rm -rf "$b"; mkdir -p "$b"
	timed "$MT-gcc1" bash -c "cd '$b' && '$SRC/gcc/configure' $(printf "'%s' " "${conf[@]}") \
		> '$LOG/$MT-gcc-configure.log' 2>&1 \
		&& make -j$JOBS all-gcc all-target-libgcc MAKEINFO=true > '$LOG/$MT-gcc1-make.log' 2>&1 \
		&& make install-gcc install-target-libgcc MAKEINFO=true > '$LOG/$MT-gcc1-install.log' 2>&1" \
		|| die "$MT gcc stage 1 failed"

	local mb="$BLD/$HID-$MT-musl"
	rm -rf "$mb"; mkdir -p "$mb"
	timed "$MT-musl" bash -c "cd '$mb' && CC='$MT-gcc' CROSS_COMPILE='$MT-' '$SRC/musl/configure' \
		--prefix=/usr --target='$MT' --disable-shared > '$LOG/$MT-musl-configure.log' 2>&1 \
		&& make -j$JOBS > '$LOG/$MT-musl-make.log' 2>&1 \
		&& make DESTDIR='$D/$MT' install > '$LOG/$MT-musl-install.log' 2>&1" || die "$MT musl failed"

	timed "$MT-gcc2" bash -c "cd '$b' && make -j$JOBS MAKEINFO=true > '$LOG/$MT-gcc2-make.log' 2>&1 \
		&& make install MAKEINFO=true > '$LOG/$MT-gcc2-install.log' 2>&1" || die "$MT gcc stage 2 failed"

	strip_host "$D"
	set_link "$D" "$PREFIX/$MT-gcc"
	write_info "$D" "$MT" "${conf[*]}"
	echo "musl: $MUSL_VER" >> "$D/BUILD-INFO.txt"
	rm -rf "$b" "$mb" "$BLD/$HID-$MT-binutils"
}

step_musl() {
	set_host ""
	hostlibs
	unpack_all
	local a
	for a in $LX_HOSTS; do
		check_space
		musl_cross "$a"
	done
}

# ---------------------------------------------------------------- lx (Canadian crosses)

# Copies the target's files of the build machine's toolchain $1 into $2: everything but the
# programs of the build machine (bin, libexec, the GCC plugin headers, the tools of fixincludes)
copy_target_files() {
	local from="$1" to="$2" tgt="$3"
	[ -d "$from/$tgt" ] || die "no $from/$tgt: build the build machine's $tgt first"
	mkdir -p "$to/$tgt"
	(cd "$from/$tgt" && tar -cf - --exclude=./bin .) | (cd "$to/$tgt" && tar -xf -)
	if [ -d "$from/lib/gcc/$tgt" ]; then
		mkdir -p "$to/lib/gcc/$tgt"
		(cd "$from/lib/gcc/$tgt" && tar -cf - --exclude='*/plugin' --exclude='*/install-tools' .) \
			| (cd "$to/lib/gcc/$tgt" && tar -xf -)
	fi
	if [ -d "$from/share/gcc-$GCC_VER" ]; then
		mkdir -p "$to/share"
		cp -a "$from/share/gcc-$GCC_VER" "$to/share/"
	fi
}

# An ELF target on an lx host: binutils, the GCC compiler, GDB, and the target files of the build
# machine's toolchain
lx_elf() {
	set_target "$1"
	[ -x "$AD/bin/$T-gcc" ] || die "no $AD: build $1 for the build machine first"
	check_space
	rm -rf "$TD"; mkdir -p "$TD"
	# the build machine's tools of the target (ar, ranlib, as of the target libraries' checks)
	local OP="$PATH"
	export PATH="$AD/bin:$PATH"
	timed "$HID-$T-binutils" elf_binutils
	copy_target_files "$AD" "$TD" "$T"
	MK_ALL=all-gcc MK_INSTALL=install-gcc timed "$HID-$T-gcc" autotools "$T-gcc" "$SRC/gcc/configure" "${GCC_CONF[@]}"
	# the headers fixincludes made on the build machine, so that both compile the same
	(cd "$AD/lib/gcc/$T/$GCC_VER" && tar -cf - include include-fixed) | (cd "$TD/lib/gcc/$T/$GCC_VER" && tar -xf -)
	timed "$HID-$T-gdb" elf_gdb
	strip_host "$TD"
	write_info "$TD" "$T" "${GCC_CONF[*]}"
	{ echo "newlib: $NEWLIB_VER (the target libraries of $AD)"; echo "gdb: $GDB_VER"; } >> "$TD/BUILD-INFO.txt"
	rm -rf "$BLD/$HID-$T-binutils" "$BLD/$HID-$T-gcc"
	export PATH="$OP"
}

lx_mingw() {
	local D="$HDIR/tessron-$MGW_TARGET-gcc-$GCC_VER-$PKG_REV" A="$PREFIX/tessron-$MGW_TARGET-gcc-$GCC_VER-$PKG_REV"
	[ -x "$A/bin/$MGW_TARGET-gcc" ] || die "no $A: build mingw for the build machine first"
	check_space
	rm -rf "$D"; mkdir -p "$D"
	PKGVERSION="TessronOS x86_64 GCC ${GCC_VER}-${PKG_REV}"
	local OP="$PATH"
	export PATH="$A/bin:$PATH"
	local plug=(--disable-plugins)
	timed "$HID-mgw-binutils" autotools mgw-binutils "$SRC/binutils/configure" \
		--prefix="$D" --target=$MGW_TARGET "${HCONF[@]}" --with-sysroot="$D" \
		--with-pkgversion="$PKGVERSION" --disable-nls --disable-werror --disable-gdb --disable-gdbserver \
		--disable-sim --disable-libdecnumber --disable-readline --disable-gprofng --disable-multilib \
		"${plug[@]}" --enable-deterministic-archives
	copy_target_files "$A" "$D" "$MGW_TARGET"
	ln -sfn "$MGW_TARGET" "$D/mingw"
	mgw_gcc_conf "$D"
	MK_ALL=all-gcc MK_INSTALL=install-gcc timed "$HID-mgw-gcc" autotools mgw-gcc "$SRC/gcc/configure" "${MGW_CONF[@]}"
	(cd "$A/lib/gcc/$MGW_TARGET/$GCC_VER" && tar -cf - include include-fixed) | (cd "$D/lib/gcc/$MGW_TARGET/$GCC_VER" && tar -xf -)
	strip_host "$D"
	write_info "$D" "$MGW_TARGET" "${MGW_CONF[*]}"
	echo "mingw-w64: $MINGW_VER (the target libraries of $A)" >> "$D/BUILD-INFO.txt"
	rm -rf "$BLD/$HID-mgw-binutils" "$BLD/$HID-mgw-gcc"
	export PATH="$OP"
}

step_lx() {
	unpack_all
	unpack "mingw-w64-v$MINGW_VER.tar.bz2" mingw-w64
	local h p
	for h in $LX_HOSTS; do
		set_host "$h"
		timed "$HID-hostlibs" hostlibs
		for p in $LX_PARTS; do
			case "$p" in
			aarch64|x86_64) lx_elf "$p" ;;
			mingw) lx_mingw ;;
			nasm) timed "$HID-nasm" nasm_build ;;
			*) die "unknown part of lx: $p" ;;
			esac
		done
	done
}

# ---------------------------------------------------------------- strip, info

host_strip_files() {
	local s=strip
	[ -n "${HTRIPLE:-}" ] && s="$HTRIPLE-strip"
	"$s" --strip-unneeded "$@" 2>/dev/null || true
}

# Takes the debug information out of the host's programs only (never the target's .a or .o)
strip_host() {
	local dir="$1" f want
	case "${HARCH:-}" in
	aarch64) want='ELF 64-bit LSB *ARM aarch64*' ;;
	*) want='ELF 64-bit LSB *x86-64*' ;;
	esac
	while IFS= read -r -d '' f; do
		# shellcheck disable=SC2254
		case "$(file -b "$f")" in $want) host_strip_files "$f" ;; esac
	done < <(find "$dir/bin" "$dir/libexec" "$dir"/*/bin -type f -perm -u+x -print0 2>/dev/null)
}

write_info() {
	local dir="$1" tgt="$2" conf="$3"
	{
		echo "TessronOS $tgt toolchain, built $(date '+%Y-%m-%d %H:%M') on $(uname -sr)"
		echo "host: ${HTRIPLE:-$BUILD_TRIPLE}"
		echo "build machine's gcc: $(gcc --version | head -1)"
		echo "binutils: $BINUTILS_VER"
		echo "gcc: $GCC_VER"
		echo "gcc configure: $conf"
	} > "$dir/BUILD-INFO.txt"
	[ -f "$LOG/times.txt" ] && cp "$LOG/times.txt" "$dir/BUILD-TIMES.txt"
	return 0
}

# ---------------------------------------------------------------- tpk

# One package of each lx toolchain: its tree made into the objects TessronOS keeps files as
# (tools/mktpk.py --tree), its top named by the toolchain's name without the version
# (/aarch64-none-elf-gcc), so that an update keeps the path and writes over the same objects.
step_tpk() {
	mkdir -p "$TPK_OUT"
	local h d name id
	for h in $LX_HOSTS; do
		for d in "$PREFIX/lx-$h"/tessron-*; do
			[ -d "$d" ] || continue
			name="${d##*/}"
			id="${name#tessron-}"; id="${id%-*-*}"
			timed "tpk-$h-$name" python3 -I "$TOP/tools/mktpk.py" --tree "$d" --id "$id" \
				--version "$(ver_of "$name")-$PKG_REV" --arch "$h" \
				-o "$TPK_OUT/$name-$h.tpk"
		done
	done
	ls -l "$TPK_OUT"
}

ver_of() {
	case "$1" in
	*nasm*) echo "$NASM_VER" ;;
	*) echo "$GCC_VER" ;;
	esac
}

# ---------------------------------------------------------------- lxtest

# A package of the part of each lx compiler that ktest's lx (part lxtc) installs and compiles
# with: the driver (and its hard link with the version, which the package makes a link), cc1,
# as, objdump and GCC's headers, under the same id as the whole toolchain's package
step_lxtest() {
	local h out a tn st
	for h in $LX_HOSTS; do
		out="$HOME/tessronos-tchain-test-$h"
		rm -rf "$out"; mkdir -p "$out"
		for a in aarch64-none-elf x86_64-elf; do
			tn="tessron-$a-gcc-$GCC_VER-$PKG_REV"
			local d="$PREFIX/lx-$h/$tn"
			[ -x "$d/bin/$a-gcc" ] || die "no $d"
			st="$WORK/lxtest-$h/$tn"
			rm -rf "$st"
			mkdir -p "$st/bin" "$st/$a/bin" "$st/libexec/gcc/$a/$GCC_VER" "$st/lib/gcc/$a"
			cp -a "$d/bin/$a-gcc" "$d/bin/$a-gcc-$GCC_VER" "$d/bin/$a-objdump" "$st/bin/"
			cp "$d/$a/bin/as" "$st/$a/bin/"
			cp "$d/libexec/gcc/$a/$GCC_VER/cc1" "$st/libexec/gcc/$a/$GCC_VER/"
			cp -a "$d/lib/gcc/$a/$GCC_VER" "$st/lib/gcc/$a/"
			rm -f "$st/lib/gcc/$a/$GCC_VER"/*.a "$st/lib/gcc/$a/$GCC_VER"/*/*.a
			python3 -I "$TOP/tools/mktpk.py" --tree "$st" --id "$a-gcc" \
				--version "$GCC_VER-$PKG_REV" --arch "$h" -o "$out/tchain-${a%%-*}.tpk"
		done
		cp "$TOP/tools/toolchain/lxtest.sh" "$out/tchain.sh"
		rm -rf "$WORK/lxtest-$h"
		ls -l "$out"
	done
}

# ---------------------------------------------------------------- test

step_test() {
	local t; t=$(mktemp -d)
	# shellcheck disable=SC2064
	trap "rm -rf '$t'" EXIT
	test_aarch64 "$t"
	test_x86_64 "$t"
	rm -rf "$t"
	trap - EXIT
}

test_aarch64() {
	local t="$1" A="$PREFIX/tessron-aarch64-none-elf-gcc-$GCC_VER-$PKG_REV/bin/aarch64-none-elf-"
	[ -x "${A}gcc" ] || { say "aarch64-none-elf: not built, skipped"; return 0; }
	say "aarch64-none-elf: $("${A}gcc" --version | head -1)"
	say "multilib: $("${A}gcc" -print-multi-lib | paste -sd ' ')"
	[ "$("${A}gcc" -print-multi-lib)" = ".;" ] || die "aarch64 multilib set is not as expected"
	# the kernel's flags (build_make/common.mk): no FP/SIMD registers, no unaligned access,
	# atomics as instructions
	cat > "$t/a.c" <<'EOF'
#include <string.h>
static char buf[64];
static int lock;
unsigned long kdiv(unsigned __int128 a, unsigned long b) { return (unsigned long)(a / b); }
void _start(void)
{
	volatile unsigned long r = kdiv(12345678901234567890UL, 7) + __builtin_popcountl(255);
	memcpy(buf, "tessron", 8);
	r += strlen(buf) + (unsigned long)memchr(buf, 's', sizeof buf);
	r += __atomic_fetch_add(&lock, 1, __ATOMIC_SEQ_CST) + __sync_val_compare_and_swap(&lock, 1, 2);
	(void)r;
	for (;;) __asm__ volatile("wfe");
}
EOF
	"${A}gcc" -march=armv8.2-a -mno-outline-atomics -mgeneral-regs-only -mstrict-align -ffreestanding -O2 \
		-nostdlib -static -Wl,--gc-sections -Wl,-Ttext=0x200000 -o "$t/a.elf" "$t/a.c" -lc -lgcc || die "aarch64 kernel link failed"
	"${A}objdump" -d "$t/a.elf" > "$t/a.dis"
	! grep -q '__aarch64_' "$t/a.dis" || die "aarch64: outline atomics with -mno-outline-atomics"
	grep -qE '\s(ldaddal|casal)\s' "$t/a.dis" || die "aarch64: no LSE atomics"
	say "aarch64 kernel flags: $("${A}size" "$t/a.elf" | tail -1)"
	cat > "$t/u.cc" <<'EOF'
#include <cstdio>
#include <string>
#include <vector>
#include <stdexcept>
int main() {
	std::vector<std::string> v{"aarch64", "newlib"};
	try { throw std::runtime_error("ok"); } catch (const std::exception &e) { v.push_back(e.what()); }
	std::printf("%s %s %s %lld %.3f\n", v[0].c_str(), v[1].c_str(), v[2].c_str(), 1LL << 40, 3.14159);
	return 0;
}
EOF
	# nosys.specs warns of each system call it stubs; only the result matters
	"${A}g++" -march=armv8.2-a -mno-outline-atomics -mstrict-align -O2 -static -o "$t/u.elf" "$t/u.cc" \
		--specs=nosys.specs -Wl,--gc-sections 2> "$t/u.log" || { cat "$t/u.log"; die "aarch64 user link failed"; }
	say "aarch64 user link (C++ exceptions, libstdc++, newlib printf, nosys.specs): $("${A}size" "$t/u.elf" | tail -1)"
	for f in crt0.o crti.o crtbegin.o crtend.o crtn.o libc.a libm.a libstdc++.a libsupc++.a libnosys.a librdimon.a libssp.a; do
		[ -f "$("${A}gcc" -print-file-name=$f)" ] || die "aarch64: no $f"
	done
	[ -x "${A}gdb" ] && say "aarch64 gdb: $("${A}gdb" --version | head -1)"
	return 0
}

test_x86_64() {
	local t="$1" E="$PREFIX/tessron-x86_64-elf-gcc-$GCC_VER-$PKG_REV/bin/x86_64-elf-"
	local M="$PREFIX/tessron-$MGW_TARGET-gcc-$GCC_VER-$PKG_REV/bin/$MGW_TARGET-"
	[ -x "${E}gcc" ] || { say "x86_64-elf: not built, skipped"; return 0; }
	say "x86_64-elf: $("${E}gcc" --version | head -1)"
	say "multilib:"; "${E}gcc" -print-multi-lib | sed 's/^/   /'
	for o in "" "-mno-red-zone" "-mno-red-zone -mcmodel=kernel"; do
		# shellcheck disable=SC2086
		printf '   %-32s %s\n' "[$o]" "$("${E}gcc" $o -print-libgcc-file-name)"
	done

	# the libgcc and newlib of no-red-zone linked into a kernel of -mcmodel=kernel in the top 2GB
	cat > "$t/k.c" <<'EOF'
#include <string.h>
static char buf[64];
unsigned long long kdiv(unsigned __int128 a, unsigned long long b) { return (unsigned long long)(a / b); }
void _start(void)
{
	volatile unsigned long long r = kdiv(12345678901234567890ULL, 7) + __builtin_popcountll(255);
	memcpy(buf, "tessron", 8);
	r += strlen(buf) + (unsigned long long)memchr(buf, 's', sizeof buf);
	(void)r;
	for (;;) __asm__ volatile("hlt");
}
EOF
	cat > "$t/k.ld" <<'EOF'
ENTRY(_start)
SECTIONS { . = 0xffffffff80100000; .text : { *(.text*) } .rodata : { *(.rodata*) } .data : { *(.data*) } .got : { *(.got*) } .bss : { *(.bss*) *(COMMON) } }
EOF
	local kopt=(-ffreestanding -O2 -mno-red-zone -mgeneral-regs-only -nostdlib -static -Wl,--gc-sections -Wl,--no-warn-rwx-segments)
	"${E}gcc" "${kopt[@]}" -mcmodel=kernel -T "$t/k.ld" -o "$t/k.elf" "$t/k.c" -lc -lgcc || die "kernel model link failed"
	say "kernel model link: entry $("${E}readelf" -h "$t/k.elf" | awk '/Entry/{print $4}'), libc $("${E}gcc" -mno-red-zone -print-file-name=libc.a)"
	sed -i 's/0xffffffff80100000/0xffff800000100000/' "$t/k.ld"
	"${E}gcc" "${kopt[@]}" -mcmodel=large -T "$t/k.ld" -o "$t/kl.elf" "$t/k.c" -lc -lgcc || die "large model link failed"
	say "large model link: entry $("${E}readelf" -h "$t/kl.elf" | awk '/Entry/{print $4}')"

	cat > "$t/u.cc" <<'EOF'
#include <cstdio>
#include <string>
#include <vector>
#include <stdexcept>
int main() {
	std::vector<std::string> v{"x86_64", "newlib"};
	try { throw std::runtime_error("ok"); } catch (const std::exception &e) { v.push_back(e.what()); }
	std::printf("%s %s %s %lld %.3f\n", v[0].c_str(), v[1].c_str(), v[2].c_str(), 1LL << 40, 3.14159);
	return 0;
}
EOF
	# newlib's x86_64-elf has no crt0 (TessronOS has its own), so the test gives an entry
	cat > "$t/start.c" <<'EOF'
#include <stdlib.h>
extern int main(void);
void _init(void) {}
void _fini(void) {}
void _start(void) { exit(main()); }
EOF
	"${E}g++" -O2 -c -o "$t/u.o" "$t/u.cc" || die "C++ compile failed"
	"${E}gcc" -O2 -c -o "$t/start.o" "$t/start.c" || die "C compile failed"
	"${E}g++" -O2 -nostartfiles -static -o "$t/u.elf" "$t/start.o" "$t/u.o" --specs=nosys.specs \
		-Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,-Ttext=0x400000 || die "user link failed"
	say "user link (C++ exceptions, libstdc++, newlib printf, nosys.specs): $("${E}size" "$t/u.elf" | tail -1)"

	if [ -x "${M}gcc" ]; then
		cat > "$t/hello.c" <<'EOF'
typedef unsigned long long UINTN;
typedef unsigned short CHAR16;
typedef UINTN EFI_STATUS;
typedef struct OUT_PROTO {
	void *Reset;
	EFI_STATUS (*OutputString)(struct OUT_PROTO *self, const CHAR16 *s);
} OUT_PROTO;
typedef struct {
	char Hdr[24];
	void *GetTime, *SetTime, *GetWakeupTime, *SetWakeupTime, *SetVirtualAddressMap, *ConvertPointer;
	void *GetVariable, *GetNextVariableName, *SetVariable, *GetNextHighMonotonicCount;
	void (*ResetSystem)(int type, EFI_STATUS status, UINTN size, void *data);
} RUNTIME;
typedef struct {
	char Hdr[24];
	CHAR16 *FirmwareVendor;
	unsigned int FirmwareRevision;
	void *ConsoleInHandle, *ConIn, *ConsoleOutHandle;
	OUT_PROTO *ConOut;
	void *StandardErrorHandle, *StdErr;
	RUNTIME *RuntimeServices;
} SYSTEM_TABLE;
EFI_STATUS efi_main(void *image, SYSTEM_TABLE *st)
{
	(void)image;
	st->ConOut->OutputString(st->ConOut, u"Hello from TessronOS x64 EFI\r\n");
	st->ConOut->OutputString(st->ConOut, st->FirmwareVendor);
	st->ConOut->OutputString(st->ConOut, u"\r\n");
	st->RuntimeServices->ResetSystem(2, 0, 0, 0);
	return 0;
}
EOF
		"${M}gcc" -ffreestanding -fno-stack-protector -fno-stack-check -fshort-wchar -mno-red-zone -O2 \
			-nostdlib -Wl,--subsystem,10 -Wl,-e,efi_main -o "$t/BOOTX64.EFI" "$t/hello.c" || die "EFI link failed"
		say "EFI app: $("${M}objdump" -p "$t/BOOTX64.EFI" | grep -E 'Magic|Subsystem' | tr -s ' \t' ' ' | paste -sd ';')"
	fi
}

# ---------------------------------------------------------------- clean

step_clean() {
	rm -rf "${WORK:?}"
	say "removed $WORK"
}

steps=("$@")
[ ${#steps[@]} -gt 0 ] || steps=(fetch aarch64 x86_64 gdb mingw test clean)
mkdir -p "$WORK" "$LOG"
for s in "${steps[@]}"; do
	case "$s" in
		fetch|gdb|mingw|nasm|musl|lx|tpk|lxtest|test|clean) timed "$s" "step_$s" ;;
		aarch64|x86_64) timed "$s" step_elf_native "$s" ;;
		elf) timed x86_64 step_elf_native x86_64 ;;
		*) die "unknown step: $s" ;;
	esac
done
