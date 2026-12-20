# tchain.sh -- run by ktest's lx (part lxtc) with BusyBox's sh.
#
# The test has installed the part of the lx toolchains on the test disk
# (/boot/tchain-*.tpk, tools/toolchain/build_toolchain.sh lxtest), each a
# package of a tree whose top "/" links to (/aarch64-none-elf-gcc,
# /x86_64-elf-gcc). Compiles a small C file with each compiler there,
# also through the link a hard link of the tree was made, and lists the
# object's code. Every line the test looks for starts with "tchain:".

BB=/boot/busybox.static
D=/tmp/tchain

$BB rm -rf $D
$BB mkdir -p $D || { echo "tchain: mkdir failed"; exit 1; }
cd $D || exit 1

$BB cat > t.c <<'EOF'
#include <stddef.h>
#include <stdint.h>
uint64_t tchain_sum(const uint32_t *p, size_t n)
{
	uint64_t s = 0;
	while (n-- > 0)
		s += *p++ * 3u;
	return s;
}
EOF

for t in aarch64-none-elf x86_64-elf; do
	d=/$t-gcc
	[ -x $d/bin/$t-gcc ] || { echo "tchain: no $d/bin/$t-gcc"; exit 1; }
	echo "tchain: $t $($BB ls -l $d/bin/$t-gcc | $BB cut -c1-10)"
	l=$($BB readlink $d/bin/$t-gcc-[0-9]*) || { echo "tchain: $t no link"; exit 1; }
	echo "tchain: $t link $l"
	echo "tchain: $($d/bin/$t-gcc-[0-9]* --version | $BB head -1)"
	$d/bin/$t-gcc -O2 -ffreestanding -c t.c -o t-$t.o || { echo "tchain: $t compile failed"; exit 1; }
	$d/bin/$t-objdump -d t-$t.o > t-$t.txt || { echo "tchain: $t objdump failed"; exit 1; }
	$BB grep -q '<tchain_sum>:' t-$t.txt || { echo "tchain: $t no tchain_sum"; exit 1; }
	echo "tchain: $t $($BB grep -m1 'file format' t-$t.txt)"
	echo "tchain: $t ok"
done
cd /
$BB rm -rf $D
echo "tchain: all ok"
