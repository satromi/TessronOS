#!/bin/bash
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

DOWNLOAD_BASE_URL="https://10.0.2.2:2182/claude-test/releases"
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
