#!/usr/bin/env python3
#
# mk.py -- the fake of Claude Code's installer for the test of the script
# 「Claude Codeを入れる」 (design 11.35.6)
#
# Copyright (C) 2026 satromi
# This software is distributed under the T-License 2.2.
#
# Writes, beside itself, the files tools/httpd_test.py answers under
# /claude-test/: install.sh, which goes the steps of the official
# installer (https://claude.ai/install.sh) one by one with the same
# commands -- the version asked for checked, root under sudo refused by
# id -u, curl or wget found by command -v, jq and zstd looked for, the
# platform from uname and the C library, the latest version, its
# manifest read by jq or by bash, the binary checked by sha256sum (the
# compressed one first when zstd is there) and run with "install" in the
# folder it was put in, and its exit code told -- and a claude that is a
# shell script. That claude checks, each time it starts, what the real
# one (a program of Bun) needs of the system as it starts and as it
# installs itself, and does what "claude install" does to the files:
#
#   - /proc/sys/vm/mmap_min_addr read by the Linux process itself, a
#     number above 0 (Bun stops with "it needs the lowest pages of the
#     address space to be unmapped" otherwise)
#   - /proc/self/exe of a program started with an interpreter (ld-musl)
#     the program's own file (Bun's process.execPath, which install
#     copies from)
#   - install: a copy of itself in $XDG_DATA_HOME/claude/versions
#     (~/.local/share), made by coreutils' cp (FICLONE, then
#     copy_file_range, as Bun's copyFile goes) and checked by sha256sum
#     to be whole, the link ~/.local/bin/claude to it, and ~/.claude.json
#     written to a file beside it and renamed over it
#
# No program of Claude Code is in it.
#
# Usage: mk.py [BASE]	BASE: the URL the machine under test reaches the
#   files at (https://10.0.2.2:2182/claude-test by default: the TLS port
#   of tools/httpd_test.py, its certificate signed by the test CA of
#   tools/tests/claude_test_tls).
#

import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
BASE = sys.argv[1] if len(sys.argv) > 1 else 'https://10.0.2.2:2182/claude-test'
VERSION = '1.0.0-test'

CLAUDE = r'''#!/bin/bash
# The fake claude of the test. What the real one needs of the system as
# it starts is checked first, each time; then it installs itself as the
# real one does, or says its version.
fail() { echo "fake claude: $*" >&2; exit 1; }

# Bun reads the lowest address a program may map and stops when it cannot
# or when it is 0: its code and heap need the lowest pages unmapped
min=
read -r min < /proc/sys/vm/mmap_min_addr || fail "cannot read /proc/sys/vm/mmap_min_addr"
case "$min" in
''|*[!0-9]*) fail "/proc/sys/vm/mmap_min_addr is not a number: $min" ;;
esac
[ "$min" -gt 0 ] || fail "/proc/sys/vm/mmap_min_addr is 0"

# Bun's process.execPath is /proc/self/exe: for a program started through
# ld-musl it must name the program's own file, which install copies
cu=/bin/coreutils
exe=$("$cu" --coreutils-prog=readlink /proc/self/exe) || fail "cannot read /proc/self/exe"
[ "$exe" -ef "$cu" ] || fail "/proc/self/exe of coreutils is $exe"

case "$1" in
install)
	data="${XDG_DATA_HOME:-$HOME/.local/share}"
	ver="$data/claude/versions/@V@"
	mkdir -p "$HOME/.local/bin" "$data/claude/versions"
	"$cu" --coreutils-prog=cp "$0" "$ver.tmp" || fail "cannot copy $0"
	a=$(sha256sum "$0" | cut -d' ' -f1)
	b=$(sha256sum "$ver.tmp" | cut -d' ' -f1)
	[ "$a" = "$b" ] || fail "the copy of $0 is not whole"
	chmod 755 "$ver.tmp"
	"$cu" --coreutils-prog=mv -f "$ver.tmp" "$ver" || fail "cannot rename $ver.tmp"
	ln -sf "$ver" "$HOME/.local/bin/claude"
	[ -x "$HOME/.local/bin/claude" ] || fail "$HOME/.local/bin/claude cannot be run"
	printf '{"installMethod":"native","autoUpdates":false}\n' > "$HOME/.claude.json.tmp"
	"$cu" --coreutils-prog=mv -f "$HOME/.claude.json.tmp" "$HOME/.claude.json" || fail "cannot rename .claude.json"
	echo "mmap_min_addr $min, execPath checked"
	echo "fake claude installed in $HOME/.local/bin"
	;;
--version)
	echo "@V@ (fake Claude Code)"
	;;
*)
	echo "fake claude $*"
	;;
esac
'''.replace('@V@', VERSION)

INSTALL = r'''#!/bin/bash
# The fake of Claude Code's installer for the tests: the steps of the
# official one with the same commands, its files from the host's test
# server.
set -e

TARGET="$1"
if [[ -n "$TARGET" ]] && [[ ! "$TARGET" =~ ^(stable|latest|[0-9]+\.[0-9]+\.[0-9]+(-[^[:space:]]+)?)$ ]]; then
	echo "Usage: $0 [stable|latest|VERSION]" >&2
	exit 1
fi

# root under sudo refused, by id -u; the fake asks id -u to answer a number
uid=$(id -u)
case "$uid" in
''|*[!0-9]*) echo "id -u did not answer a number: $uid" >&2; exit 1 ;;
esac
if [ "$uid" -eq 0 ] && [ -n "${SUDO_USER:-}" ] && [ "$SUDO_USER" != "root" ] && [ -z "${CLAUDE_INSTALL_ALLOW_SUDO:-}" ]; then
	echo "Error: do not run this installer with sudo." >&2
	exit 1
fi

DOWNLOAD_BASE_URL="@BASE@/releases"
DOWNLOAD_DIR="$HOME/.claude/downloads"

DOWNLOADER=""
if command -v curl >/dev/null 2>&1; then
	DOWNLOADER="curl"
elif command -v wget >/dev/null 2>&1; then
	DOWNLOADER="wget"
else
	echo "Either curl or wget is required but neither is installed" >&2
	exit 1
fi
HAS_JQ=false
if command -v jq >/dev/null 2>&1; then
	HAS_JQ=true
fi
HAS_ZSTD=false
if command -v zstd >/dev/null 2>&1; then
	HAS_ZSTD=true
fi
echo "downloader $DOWNLOADER, jq $HAS_JQ, zstd $HAS_ZSTD"

download_file() {
	local url="$1"
	local output="$2"
	if [ "$DOWNLOADER" = "curl" ]; then
		if [ -n "$output" ]; then
			curl -fsSL -o "$output" "$url"
		else
			curl -fsSL "$url"
		fi
	elif [ "$DOWNLOADER" = "wget" ]; then
		if [ -n "$output" ]; then
			wget -q -O "$output" "$url"
		else
			wget -q -O - "$url"
		fi
	else
		return 1
	fi
}

get_checksum_from_manifest() {
	local json="$1"
	local platform="$2"
	json=$(echo "$json" | tr -d '\n\r\t' | sed 's/ \+/ /g')
	if [[ $json =~ \"$platform\"[[:space:]]*:[[:space:]]*[{][^{}]*\"checksum\"[[:space:]]*:[[:space:]]*\"([a-f0-9]{64})\" ]]; then
		echo "${BASH_REMATCH[1]}"
		return 0
	fi
	return 1
}

get_size_from_manifest() {
	local json="$1"
	local platform="$2"
	json=$(echo "$json" | tr -d '\n\r\t' | sed 's/ \+/ /g')
	if [[ $json =~ \"$platform\"[[:space:]]*:[[:space:]]*[{][^{}]*\"size\"[[:space:]]*:[[:space:]]*([0-9]+) ]]; then
		echo "${BASH_REMATCH[1]}"
		return 0
	fi
	return 1
}

case "$(uname -s)" in
	Linux) os="linux" ;;
	*) echo "Unsupported operating system: $(uname -s)." >&2; exit 1 ;;
esac
case "$(uname -m)" in
	x86_64|amd64) arch="x64" ;;
	arm64|aarch64) arch="arm64" ;;
	*) echo "Unsupported architecture: $(uname -m)" >&2; exit 1 ;;
esac
if [ -f /lib/libc.musl-x86_64.so.1 ] || [ -f /lib/libc.musl-aarch64.so.1 ] || ldd /bin/ls 2>&1 | grep -q musl; then
	platform="linux-${arch}-musl"
else
	platform="linux-${arch}"
fi
echo "platform $platform"
mkdir -p "$DOWNLOAD_DIR"

version=$(download_file "$DOWNLOAD_BASE_URL/latest")
if [[ ! "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+ ]]; then
	echo "Failed to get a valid version" >&2
	exit 1
fi

manifest_json=$(download_file "$DOWNLOAD_BASE_URL/$version/manifest.json")
if [ "$HAS_JQ" = true ]; then
	checksum=$(echo "$manifest_json" | jq -r ".platforms[\"$platform\"].checksum // empty")
	size=$(echo "$manifest_json" | jq -r ".platforms[\"$platform\"].size // empty")
else
	checksum=$(get_checksum_from_manifest "$manifest_json" "$platform" || true)
	size=$(get_size_from_manifest "$manifest_json" "$platform" || true)
fi
if [ -z "$checksum" ] || [[ ! "$checksum" =~ ^[a-f0-9]{64}$ ]]; then
	echo "Platform $platform not found in manifest" >&2
	exit 1
fi

checksum_matches() {
	local actual
	actual=$(sha256sum "$1" | cut -d' ' -f1)
	[ "$actual" = "$2" ]
}

zst_checksum=""
if [ "$HAS_ZSTD" = true ] && [[ "$size" =~ ^[1-9][0-9]*$ ]]; then
	zst_manifest_json=$(download_file "$DOWNLOAD_BASE_URL/$version/manifest.zst.json" 2>/dev/null || true)
	if [ "$HAS_JQ" = true ]; then
		zst_checksum=$(echo "$zst_manifest_json" | jq -r ".platforms[\"$platform\"].checksum // empty" 2>/dev/null || true)
	else
		zst_checksum=$(get_checksum_from_manifest "$zst_manifest_json" "$platform" || true)
	fi
fi

binary_path="$DOWNLOAD_DIR/claude-$version-$platform"
verified=false
if [[ "$zst_checksum" =~ ^[a-f0-9]{64}$ ]]; then
	if download_file "$DOWNLOAD_BASE_URL/$version/$platform/claude.zst" "$binary_path.zst" \
		&& checksum_matches "$binary_path.zst" "$zst_checksum"; then
		zstd -d -q -c "$binary_path.zst" 2>/dev/null | head -c "$size" > "$binary_path" || true
		if checksum_matches "$binary_path" "$checksum"; then
			verified=true
		fi
	fi
	rm -f "$binary_path.zst"
fi
if [ "$verified" = false ]; then
	if ! download_file "$DOWNLOAD_BASE_URL/$version/$platform/claude" "$binary_path"; then
		echo "Download failed" >&2
		rm -f "$binary_path"
		exit 1
	fi
	if ! checksum_matches "$binary_path" "$checksum"; then
		echo "Checksum verification failed" >&2
		rm -f "$binary_path"
		exit 1
	fi
fi

chmod +x "$binary_path"

echo "Setting up Claude Code..."
install_code=0
(cd "$DOWNLOAD_DIR" && exec "$binary_path" install ${TARGET:+"$TARGET"}) || install_code=$?

rm -f "$binary_path"

if [ "$install_code" -ne 0 ]; then
	if [ "$install_code" -ge 128 ] && [ -t 0 ]; then
		stty sane 2>/dev/null || true
	fi
	if [ "$install_code" -eq 137 ] && [ "$os" = "linux" ]; then
		echo "Installation was killed before it could finish (exit code 137). This usually means the system ran out of memory." >&2
	elif [ "$install_code" -ge 128 ]; then
		echo "Installation was killed before it could finish (exit code $install_code)." >&2
	fi
	exit "$install_code"
fi

echo ""
echo "Installation complete!"
echo ""
'''.replace('@BASE@', BASE)


def put(rel, data, mode=0o644):
    p = os.path.join(HERE, *rel.split('/'))
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'w', encoding='utf-8', newline='\n') as f:
        f.write(data)
    os.chmod(p, mode)


def main():
    put('install.sh', INSTALL, 0o755)
    put('releases/latest', VERSION)
    sha = hashlib.sha256(CLAUDE.encode('utf-8')).hexdigest()
    plats = {}
    for plat in ('linux-arm64-musl', 'linux-x64-musl'):
        put('releases/%s/%s/claude' % (VERSION, plat), CLAUDE, 0o755)
        plats[plat] = {'checksum': sha, 'size': len(CLAUDE.encode('utf-8'))}
    put('releases/%s/manifest.json' % VERSION, json.dumps({'version': VERSION, 'platforms': plats}, indent=2) + '\n')


if __name__ == '__main__':
    main()
