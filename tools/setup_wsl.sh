#!/usr/bin/env bash
#
# The tools TessronOS is built with (WSL2 Ubuntu / Linux x86_64)
#
# QEMU of a pinned xPack release is unpacked into $PREFIX (default ~/.local/xPacks), and the
# aarch64-none-elf toolchain (binutils, GCC, newlib, GDB) is built there from verified sources by
# tools/toolchain/build_toolchain.sh (an hour or so). No root is needed. Afterwards, source
# tools/env.sh to have them on PATH.
#
#   ./tools/setup_wsl.sh            # only what is not there yet
#   ./tools/setup_wsl.sh --force    # again
#
set -euo pipefail

QEMU_VER="9.2.4-1"        # xpack-dev-tools/qemu-arm-xpack
PREFIX="${TS_XPACK_PREFIX:-$HOME/.local/xPacks}"
FORCE=0
[ "${1:-}" = "--force" ] && FORCE=1

arch="$(uname -m)"
case "$arch" in
	x86_64)  plat="linux-x64" ;;
	aarch64) plat="linux-arm64" ;;
	*) echo "unsupported host arch: $arch" >&2; exit 1 ;;
esac

fetch_xpack() {
	# $1 = リポジトリ名, $2 = パッケージ名, $3 = バージョン, $4 = リンク名
	local repo="$1" pkg="$2" ver="$3" link="$4"
	local dir="$PREFIX/${pkg}-${ver}"
	local tar="${pkg}-${ver}-${plat}.tar.gz"
	local url="https://github.com/xpack-dev-tools/${repo}/releases/download/v${ver}/${tar}"

	if [ -d "$dir/bin" ] && [ "$FORCE" = 0 ]; then
		echo "== $pkg $ver: already installed ($dir)"
	else
		echo "== $pkg $ver: downloading $url"
		mkdir -p "$PREFIX"
		local tmp
		tmp="$(mktemp -d)"
		curl -fSL --retry 3 -o "$tmp/$tar" "$url"
		rm -rf "$dir"
		tar -xzf "$tmp/$tar" -C "$PREFIX"
		rm -rf "$tmp"
		[ -d "$dir/bin" ] || { echo "extract failed: $dir/bin not found" >&2; exit 1; }
	fi
	ln -sfn "$dir" "$PREFIX/$link"
}

fetch_xpack qemu-arm-xpack             xpack-qemu-arm             "$QEMU_VER" qemu-arm

# The toolchain is built only when the link to it is not there or (--force) asked for
tc="$PREFIX/aarch64-none-elf-gcc/bin/aarch64-none-elf-gcc"
if [ "$FORCE" = 1 ] || ! [ -x "$tc" ] || ! "$tc" --version | grep -q TessronOS; then
	echo "== aarch64-none-elf: building (tools/toolchain/build_toolchain.sh)"
	GDB_TARGETS=aarch64 TS_TC_LINK=1 TS_XPACK_PREFIX="$PREFIX" \
		"$(dirname "$0")/toolchain/build_toolchain.sh" fetch aarch64 gdb test clean
else
	echo "== aarch64-none-elf: already built ($(readlink -f "$PREFIX/aarch64-none-elf-gcc"))"
fi

# apt が対話なしで使えるときだけ補助ツールを入れる(dtc, gdb-multiarch)
if command -v apt-get >/dev/null 2>&1 && sudo -n true 2>/dev/null; then
	sudo apt-get install -y --no-install-recommends device-tree-compiler gdb-multiarch >/dev/null
	echo "== apt: device-tree-compiler gdb-multiarch installed"
else
	echo "== apt: skipped (no passwordless sudo). Install manually if needed:"
	echo "     sudo apt-get install device-tree-compiler gdb-multiarch"
fi

echo
echo "== done. Add to your shell:"
echo "     source $(cd "$(dirname "$0")" && pwd)/env.sh"
"$PREFIX/aarch64-none-elf-gcc/bin/aarch64-none-elf-gcc" --version | head -1
"$PREFIX/qemu-arm/bin/qemu-system-aarch64" --version | head -1
