#!/bin/sh
#
# devsetup.sh -- the Linux programs the build of TessronOS uses, put in on
# TessronOS by lxpkg from Alpine Linux (docs/design/12-development.md 12.2.3)
#
# Copyright (C) 2026 satromi
# This software is distributed under the T-License 2.2.
#
# Run on TessronOS by an administrator (lxpkg asks for the password when
# the caller may not write bin), with tsh or BusyBox's sh, as bash is one
# of what it puts in:
#
#	sh devsetup.sh [-m MIRROR]
#
# MIRROR is where the packages are got (lxpkg -m; the default is Alpine's
# own mirror). LXPKG, when set, is the lxpkg run (the test's /boot/LXPKG.ELF).
# The cross toolchains are not among them: they come as TessronOS's
# packages (.tpk, design 12.1.1), put in from システム環境設定.
# Neither are the browser and mozc, which are brought in built.
#
# The list below is also what tools/lx/testmirror.py --build copies for
# the test of the build on TessronOS (ktest lx, part lxdev): keep it on
# the one line PKGS="...".
#
#   make bash               the build itself; its recipes run with bash
#   coreutils findutils grep sed gawk diffutils
#                           what the makefiles and the scripts of tools/ call
#   tar gzip xz patch curl  the sources of the parts built outside the tree
#                           (NetBSD, OpenBSD, ACPICA, ...) unpacked and patched
#   flock util-linux        tools/mklock.sh and the locks of the shared parts
#   git                     the sources
#   python3 py3-pillow py3-fonttools
#                           the volumes and images (tools/mktsfs, mksd.py),
#                           the pictures and the fonts of the system
#   file openssl            what a script asks of a file, the sums and signatures
#
PKGS="make bash coreutils findutils grep sed gawk diffutils tar gzip xz patch curl flock util-linux git python3 py3-pillow py3-fonttools file openssl"

LXPKG=${LXPKG:-lxpkg}
if [ "$1" = "-m" ] && [ -n "$2" ]; then
	$LXPKG -m "$2" add $PKGS || exit
else
	$LXPKG add $PKGS || exit
fi
# Where the system has a command of the same name (CMDS=1: grep, sed, tar,
# ...), lxpkg puts the package's in /lib/lxpkg/bin. The makefile puts that
# first in PATH; a shell of one's own does as it.
echo "devsetup: put PATH=/lib/lxpkg/bin:\$PATH to use the GNU commands before the system's"
