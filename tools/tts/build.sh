#!/bin/bash
#
# tools/tts/build.sh — 音声合成のライブラリ(lib/libtts)と、それが読む辞書と声のレコードを建てる
# (設計書 6.5.9)
#
#   OUT=<置き場> CC=<gcc> CXX=<g++> AR=<ar> TS_FLAGS="<旗>" bash tools/tts/build.sh
#
# makefile(cxxrt.mk の TTS_LIB)が、C++ のプログラムと同じコンパイラと旗(TSPOSIX_FLAGS)を
# 渡して実行する。作るものは次の2つ。
#
#   OUT/libtts.a  Open JTalk 1.11(MeCab を含む)、hts_engine API 1.10、Flite 2.2 と英語の声
#                 cmu_us_slt、lib/libtts の呼び口、DEFLATE の展開(outer_kernel/img/inflate.c)
#   OUT/tts.rec   実身「音声合成の辞書」のレコード1。Open JTalk の辞書 naist-jdic(圧縮する)と
#                 HTS の声 nitech_jp_atr503_m001(tools/tts/mkrec.py)
#
# ソースは一度だけ SRC_HOME/dl に取得して SRC_HOME/src に展開する(リポジトリに入れない。
# 既定の ~/speech はブラウザの tools/browser/speech.sh と同じ置き場で、取得し直さない)。
# MeCab と hts_engine は、辞書と声のファイルを tts_file から読むように写しを書き換える
# (tools/tts/patch.py)。変わったソースと旗のときだけコンパイルし直す。
#
set -e
TOP=$(cd "$(dirname "$0")/../.." && pwd)
HERE=$TOP/tools/tts
: "${OUT:?OUT}" "${CC:?CC}" "${CXX:?CXX}" "${AR:?AR}" "${TS_FLAGS:?TS_FLAGS}"
SRC_HOME=${SRC_HOME:-$HOME/speech}
JOBS=${JOBS:-8}
B=$OUT/obj
mkdir -p "$SRC_HOME/dl" "$SRC_HOME/src" "$B"

fetch() {	# file url
	[ -s "$SRC_HOME/dl/$1" ] || curl -sSL -o "$SRC_HOME/dl/$1" "$2"
}
fetch hts_engine_API-1.10.tar.gz "https://downloads.sourceforge.net/project/hts-engine/hts_engine%20API/hts_engine_API-1.10/hts_engine_API-1.10.tar.gz"
fetch open_jtalk-1.11.tar.gz "https://downloads.sourceforge.net/project/open-jtalk/Open%20JTalk/open_jtalk-1.11/open_jtalk-1.11.tar.gz"
fetch open_jtalk_dic_utf_8-1.11.tar.gz "https://downloads.sourceforge.net/project/open-jtalk/Dictionary/open_jtalk_dic-1.11/open_jtalk_dic_utf_8-1.11.tar.gz"
fetch hts_voice_nitech_jp_atr503_m001-1.05.tar.gz "https://downloads.sourceforge.net/project/open-jtalk/HTS%20voice/hts_voice_nitech_jp_atr503_m001-1.05/hts_voice_nitech_jp_atr503_m001-1.05.tar.gz"
fetch flite-2.2.tar.gz "https://github.com/festvox/flite/archive/refs/tags/v2.2.tar.gz"
S=$SRC_HOME/src
for t in hts_engine_API-1.10 open_jtalk-1.11 open_jtalk_dic_utf_8-1.11 hts_voice_nitech_jp_atr503_m001-1.05 flite-2.2; do
	[ -d "$S/$t" ] || tar xzf "$SRC_HOME/dl/$t.tar.gz" -C "$S"
done

# デバッグ情報は付けない(プログラムの実身のレコードが大きくなる)。旗が変わったら全部を作り直す
FL=""
eval "set -- $TS_FLAGS"
for f in "$@"; do [ "$f" = -g ] || FL="$FL $f"; done
FL="$FL -O2 -w -DNDEBUG -ffunction-sections -fdata-sections"
KEY=$(echo "$CC $CXX $FL" | sha1sum | cut -d' ' -f1)
if [ ! -f "$B/.flags" ] || [ "$(cat "$B/.flags")" != "$KEY" ]; then
	rm -rf "$B"
	mkdir -p "$B"
	echo "$KEY" > "$B/.flags"
fi
CCF="$CC $FL -std=gnu11"
CXXF="$CXX $FL -std=gnu++17"

# 写しを作って書き換える。書き換えた結果が前と同じファイルは時刻を保ち、コンパイルし直さない
P=$B/patched
rm -rf "$P.new"
mkdir -p "$P.new"
cp -r "$S/open_jtalk-1.11/mecab/src" "$P.new/mecab"
cp -r "$S/hts_engine_API-1.10/lib" "$P.new/hts"
cp -r "$S/hts_engine_API-1.10/include" "$P.new/hts_include"
cat > "$P.new/mecab/config.h" <<'EOF'
#define HAVE_STRING_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_UNISTD_H 1
#define HAVE_FCNTL_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_DIRENT_H 1
#define MECAB_USE_UTF8_ONLY 1
EOF
python3 "$HERE/patch.py" "$P.new"
if [ -d "$P" ]; then
	(cd "$P.new" && find . -type f) | while read -r f; do
		if [ -f "$P/$f" ] && cmp -s "$P/$f" "$P.new/$f"; then touch -r "$P/$f" "$P.new/$f"; fi
	done
fi
rm -rf "$P"
mv "$P.new" "$P"

objs=()
cc() {	# compiler src obj flags...
	local c=$1 src=$2 o=$3
	shift 3
	objs+=("$o")
	if [ ! -f "$o" ] || [ "$src" -nt "$o" ]; then
		( $c "$@" -c "$src" -o "$o" || { echo "tts: $src failed"; exit 1; } ) &
		if [ "$(jobs -r | wc -l)" -ge "$JOBS" ]; then wait -n || exit 1; fi
	fi
	return 0
}

OJ=$S/open_jtalk-1.11
mkdir -p "$B/hts" "$B/ojt" "$B/mecab" "$B/flite" "$B/tts"
for f in "$P"/hts/*.c; do
	cc "$CCF" "$f" "$B/hts/$(basename "${f%.c}").o" -I"$P/hts_include" -DAUDIO_PLAY_NONE
done
OJI="-I$OJ/text2mecab -I$OJ/mecab/src -I$OJ/mecab2njd -I$OJ/njd -I$OJ/njd_set_pronunciation -I$OJ/njd_set_digit
 -I$OJ/njd_set_accent_phrase -I$OJ/njd_set_accent_type -I$OJ/njd_set_unvoiced_vowel -I$OJ/njd_set_long_vowel
 -I$OJ/njd2jpcommon -I$OJ/jpcommon -I$P/hts_include -DCHARSET_UTF_8 -DASCII_HEADER"
for d in text2mecab mecab2njd njd njd_set_pronunciation njd_set_digit njd_set_accent_phrase njd_set_accent_type \
	 njd_set_unvoiced_vowel njd_set_long_vowel njd2jpcommon jpcommon; do
	for f in "$OJ/$d"/*.c; do
		cc "$CCF" "$f" "$B/ojt/$(basename "${f%.c}").o" $OJI
	done
done
MEC="-I$P/mecab -DHAVE_CONFIG_H -DDIC_VERSION=102 -DPACKAGE=\"open_jtalk\" -DVERSION=\"1.11\"
 -DMECAB_DEFAULT_RC=\"dummy\" -DMECAB_DEFAULT_CHARSET=\"UTF-8\" -DMECAB_USE_UTF8_ONLY -DCHARSET_UTF_8"
for f in char_property connector context_id dictionary dictionary_rewriter feature_index iconv_utils libmecab \
	 mecab nbest_generator param string_buffer tagger tokenizer utils viterbi writer; do
	cc "$CXXF" "$P/mecab/$f.cpp" "$B/mecab/$f.o" $MEC $OJI -fexceptions
done

FT=$S/flite-2.2
FLI="-I$FT/include -I$FT/lang/usenglish -I$FT/lang/cmulex -DCST_NO_SOCKETS -DCST_AUDIO_NONE"
for f in $(cd "$FT" && find src -name '*.c' ! -path '*/audio/au_*' ! -name 'cst_socket.c' ! -name 'cst_mmap_posix.c' ! -name 'cst_mmap_win32.c' \
		! -name 'cst_file_palmos.c' ! -name 'cst_file_wince.c' ! -path '*/wavesynth/*_lpc*' | sort) \
	 src/audio/au_none.c src/audio/au_streaming.c 	 $(cd "$FT" && ls lang/usenglish/*.c lang/cmulex/*.c lang/cmu_us_slt/*.c | grep -Ev '(_raw|_huff_table|_num_bytes)[.]c$'); do
	cc "$CCF" "$FT/$f" "$B/flite/$(echo "$f" | tr '/' '_' | sed 's/\.c$/.o/')" $FLI -I"$FT/lang/cmu_us_slt"
done

# 呼び口は、読むヘッダ(tts.h、sysdef.h)が変わったときもコンパイルし直す
for h in "$TOP/include/ts/tts.h" "$TOP/include/ts/sysdef.h"; do
	if [ "$h" -nt "$B/tts/tts.o" ]; then rm -f "$B/tts/tts.o"; fi
done
cc "$CCF" "$TOP/lib/libtts/tts.c" "$B/tts/tts.o" -Wall
cc "$CCF" "$TOP/lib/libtts/tts_eng.c" "$B/tts/tts_eng.o" $OJI -I"$P/mecab" $FLI
cc "$CCF" "$TOP/outer_kernel/img/inflate.c" "$B/tts/inflate.o" -DTV_USER
while [ "$(jobs -r | wc -l)" -gt 0 ]; do wait -n || exit 1; done

rm -f "$OUT/libtts.a.new"
"$AR" rcs "$OUT/libtts.a.new" "${objs[@]}"
mv "$OUT/libtts.a.new" "$OUT/libtts.a"

REC=$OUT/tts.rec
if [ ! -f "$REC" ] || [ "$HERE/mkrec.py" -nt "$REC" ]; then
	python3 "$HERE/mkrec.py" "$S/open_jtalk_dic_utf_8-1.11" \
		"$S/hts_voice_nitech_jp_atr503_m001-1.05/nitech_jp_atr503_m001.htsvoice" "$REC"
fi
echo "tts: $(stat -c %s "$OUT/libtts.a") bytes of code, $(stat -c %s "$REC") of data"
