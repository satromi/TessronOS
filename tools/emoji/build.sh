#!/bin/bash
# The colour emoji face etc/font/Noto-COLRv1.ttf (design 10.3.2): Noto Color Emoji
# with COLR version 1, taken from the release written in tools/emoji/sources.txt
# and checked against its SHA-256. `make emoji-font` runs this. The file is kept
# in git; this is run to move it to a new release (change sources.txt first).
#
# The face is not changed. After it is put in etc/font, the objects of the font
# box are written again (tools/mkobj.py def): the object's metadata holds the
# file's size, and the box links to every face.
set -eu
TOP=$(cd "$(dirname "$0")/../.." && pwd)
SRC=$TOP/tools/emoji/sources.txt
FONTBOX=01a0d6d1-08e3-78ea-97a3-532747a3f4d8
val() { awk -v k="$1" '$1 == k { print $2 }' "$SRC"; }
TAG=$(val tag)
FILE=$(val file)
SUM=$(val sha256)
OUT=$TOP/etc/font/$(basename "$FILE")

if [ -f "$OUT" ] && echo "$SUM  $OUT" | sha256sum -c --quiet - 2>/dev/null; then
	echo "emoji: $OUT is already the release $TAG"
else
	TMP=$(mktemp -d)
	trap 'rm -rf "$TMP"' EXIT
	curl -sSfL -o "$TMP/face.ttf" "https://raw.githubusercontent.com/googlefonts/noto-emoji/$TAG/$FILE"
	if ! echo "$SUM  $TMP/face.ttf" | sha256sum -c --quiet -; then
		echo "emoji: $FILE of $TAG is not the file written down (SHA-256)" >&2
		exit 1
	fi
	cp "$TMP/face.ttf" "$OUT"
	echo "emoji: $OUT from $TAG, $(stat -c %s "$OUT") bytes"
fi

# the font box's objects, this one among them
python3 "$TOP/tools/mkobj.py" def "$FONTBOX" $(ls "$TOP"/etc/font/*.ttf "$TOP"/etc/font/*.otf | grep -v koganei.ttf)
