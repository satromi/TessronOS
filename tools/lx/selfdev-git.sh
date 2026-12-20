#!/bin/bash
#
# selfdev-git.sh -- git on TessronOS, under the person's own object
# (ktest lx, part lxdev: the first step of the development on TessronOS,
# docs/design/12-development.md 12.2.3)
#
# Copyright (C) 2026 satromi
# This software is distributed under the T-License 2.2.
#
# Run by bash of lxpkg with the credentials of an account made for the
# test, given after it started (it reads one line first):
#
#	bash selfdev-git.sh HOME
#
# HOME is the account's own object (/USERS/<name>). A small bare
# repository (/boot/selfdev-bare.tar, made by tools/lx/selfdev_test.sh) is
# unpacked there and cloned with core.autocrlf=false; a file changed and
# one with CRLF added are seen by status, committed, and seen by log and
# diff; the CRLF are kept as they were; the commit is pushed back into the
# bare one, and fsck finds both whole. Every line the test looks for
# starts with "selfdev: ".
#
read -r _
BOOT=${BOOT:-$(dirname "$0")}
export HOME=$1 PATH=/lib/lxpkg/bin:/bin LANG=C.UTF-8 GIT_CONFIG_NOSYSTEM=1
say() { echo "selfdev: $*"; }
fail() { say "FAILED $*"; exit 1; }

cd "$HOME" || fail "no home $HOME"
rm -rf bare.git work
mkdir bare.git && tar xf "$BOOT/selfdev-bare.tar" -C bare.git || fail "untar"
git config --global user.name "selfdev test" || fail "config"
git config --global user.email selfdev@example.invalid
git config --global core.autocrlf false
git config --global init.defaultBranch main
git clone -q bare.git work || fail "clone"
cd work || fail "no work"
say "cloned $(git rev-list --count HEAD) commits autocrlf $(git config core.autocrlf)"
printf 'line one\r\nline two\r\n' > crlf.txt
echo "changed on TessronOS" >> README
git status --short | sed 's/^/selfdev: status /'
git add -A || fail "add"
git commit -q -m "changed on TessronOS" || fail "commit"
say "log $(git log --oneline | wc -l)"
git log -1 --format='selfdev: last %s'
git diff --stat HEAD~1 HEAD | tail -1 | sed 's/^ */selfdev: diffstat /'
git diff HEAD~1 HEAD -- README | grep '^+changed' | sed 's/^/selfdev: diffline /'
say "crlf $(git cat-file -p HEAD:crlf.txt | od -An -c | tr -d ' \n')"
say "status after $(git status --porcelain | wc -l)"
git push -q origin main || fail "push"
say "pushed $(git --git-dir=../bare.git rev-list --count main)"
git fsck --no-progress && git --git-dir=../bare.git fsck --no-progress || fail "fsck"
cd "$HOME" && rm -rf bare.git work
say "git done"
