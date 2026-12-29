#
# posix.mk — POSIX のプログラム(コマンドとシェル)の土台(設計書 5.8)
#
#   lib/libposix は newlib の下回り(_read・_write など)と、newlib が系に任せる POSIX の
#   関数を、ファイルの層(fs_)・POSIX のプロセスの呼出し(include/ts/psx.h)・実身(ob_)の上に
#   作る。コマンドとシェルは include/posix(newlib の頭書きを広げたもの)で翻訳し、
#   psx_crt.o から始まって libposix.a と newlib を結ぶ。ブラウザが結ぶ lib/libcxxrt と
#   include/tsposix には触れない。
#

PSX_DIR    := $(TOP)/lib/libposix
PSX_OUT    := $(UOBJ)/psx
PSX_LIB    := $(PSX_OUT)/libposix.a
PSX_CRT    := $(PSX_OUT)/psx_crt.o

# コマンドの翻訳の旗: 浮動小数を使い(-mgeneral-regs-only を外す)、include/posix を newlib より先に読む
PSX_INC    := -I$(TOP)/include/posix
PSX_CFLAGS := $(ARCHFLAGS) $(UARCH_FP) -fno-stack-protector -O2 -g -std=gnu11 \
	      -ffunction-sections -fdata-sections -D_GNU_SOURCE -D_POSIX_TIMERS=1 \
	      -D_POSIX_MONOTONIC_CLOCK=200112L $(PSX_INC)
PSX_LDFLAGS := $(ARCHFLAGS) -nostdlib -nostartfiles -static -T $(USER_LD) -Wl,--build-id=none \
	       -Wl,--gc-sections
PSX_LIBS   := -Wl,--start-group $(PSX_LIB) -lm -lc -lgcc -Wl,--end-group

# libposix 自身は系の頭書き(include/ts)も読む。tk/typedef.h の W・UW を 32 ビットにする(config.h と同じ)
PSX_KCFLAGS := $(PSX_CFLAGS) -Wall -Wno-unused-parameter -DCHK_TKERNEL_CONST -DUSE_STDINC_STDINT=1 -include stdint.h \
	       -I$(TOP)/include -I$(TOP)/config

PSX_SRCS   := $(wildcard $(PSX_DIR)/*.c)
PSX_OBJS   := $(patsubst $(PSX_DIR)/%.c,$(PSX_OUT)/%.o,$(PSX_SRCS)) \
	      $(PSX_OUT)/psx_stub.o $(PSX_OUT)/svc_stub.o $(PSX_OUT)/ts_random.o
PSX_HDRS   := $(wildcard $(TOP)/include/posix/*.h) $(wildcard $(TOP)/include/posix/sys/*.h) \
	      $(wildcard $(TOP)/include/posix/machine/*.h) $(PSX_DIR)/psx_int.h \
	      $(TOP)/include/ts/psx.h $(TOP)/include/ts/psxid.h $(TOP)/include/ts/fs.h $(TOP)/include/ts/svc.h \
	      $(TOP)/lib/libts/ts_random.h
# アーキテクチャの置き場の C(x86_64/ だけにある)
ifneq ($(UARCH_DIR),)
PSX_ASRCS  := $(wildcard $(PSX_DIR)/$(UARCH_DIR)*.c)
PSX_OBJS   += $(patsubst $(PSX_DIR)/$(UARCH_DIR)%.c,$(PSX_OUT)/%.o,$(PSX_ASRCS))
# newlib の stdio が呼ぶ状態の問合せは libposix のもの(psx_nlstat.c)を先に結ぶ
PSX_LDFLAGS += -Wl,-u,_fstat_r -Wl,-u,_stat_r

$(PSX_OUT)/%.o: $(PSX_DIR)/$(UARCH_DIR)%.c $(PSX_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(PSX_KCFLAGS) -c -o $@ $<
endif

$(PSX_OUT)/%.o: $(PSX_DIR)/%.c $(PSX_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(PSX_KCFLAGS) -c -o $@ $<

$(PSX_OUT)/%.o: $(PSX_DIR)/$(UARCH_DIR)%.S $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'AS  $@'
	@$(CC) $(ARCHFLAGS) -I$(TOP)/include -c -o $@ $<

$(PSX_OUT)/svc_stub.o: $(TOP)/lib/libts/$(UARCH_DIR)svc_stub.S $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'AS  $@'
	@$(CC) $(ARCHFLAGS) -I$(TOP)/include -c -o $@ $<

$(PSX_OUT)/ts_random.o: $(TOP)/lib/libts/ts_random.c $(TOP)/include/ts/ob.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(PSX_KCFLAGS) -c -o $@ $<

$(PSX_LIB): $(PSX_OBJS)
	@rm -f $@
	@$(AR) rcs $@ $(filter-out $(PSX_CRT),$^)

# 土台の試験のプログラム(tests/uprog/psxtest.c): /boot に PSXTEST.ELF として載り、ktest_psx が起こす
PSXTEST_ELF := $(UOBJ)/psxtest.elf

$(PSXTEST_ELF): $(TOP)/tests/uprog/psxtest.c $(PSX_LIB) $(PSX_CRT) $(USER_LD)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(PSX_CFLAGS) -Wall $(PSX_LDFLAGS) -o $@ $(PSX_CRT) $< $(PSX_LIBS)

psx: $(PSX_LIB) $(PSXTEST_ELF)

ifeq ($(KTEST),1)
EXTRA_BOOT_FILES += $(PSXTEST_ELF)
endif

# Linux のシステムコールの試験のプログラム(tests/uprog/lxtest.c)。C ライブラリなしの静的な
# Linux の実行形式で、/boot に LXTEST.ELF として載り、ktest_lx が TS_SPN_LINUX で起こす
LXTEST_ELF := $(UOBJ)/lxtest.elf

$(LXTEST_ELF): $(TOP)/tests/uprog/lxtest.c
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ARCHFLAGS) -O2 -Wall -ffreestanding -fno-builtin -fno-stack-protector -fno-pic \
		-fno-tree-loop-distribute-patterns -static -nostdlib -Wl,-z,max-page-size=4096 -Wl,-Ttext-segment=0x200000 \
		-Wl,-e,_start -Wl,--build-id=none -o $@ $<

ifeq ($(KTEST),1)
EXTRA_BOOT_FILES += $(LXTEST_ELF)
endif

# 試験に使う Linux のプログラム(musl、BusyBox、bash、Bun、git)。tools/lx/testroot.sh が Alpine Linux の
# パッケージから取り寄せたものがあれば、試験用のディスクの /boot にだけ載せる(リリース用の
# イメージには入れない)。ないときは、ktest_lx のそれを使う試験を飛ばす
LX_TESTROOT ?= $(HOME)/tessronos-lx-test-$(ARCH)
LX_TEST_FILES := $(wildcard $(LX_TESTROOT)/bin/busybox.static $(LX_TESTROOT)/bin/busybox \
                            $(LX_TESTROOT)/lib/ld-musl-$(ARCH).so.1 $(LX_TESTROOT)/bin/bash \
                            $(LX_TESTROOT)/lib/libreadline.so.8 $(LX_TESTROOT)/lib/libncursesw.so.6 \
                            $(LX_TESTROOT)/bin/bun $(LX_TESTROOT)/lib/libstdc++.so.6 $(LX_TESTROOT)/lib/libgcc_s.so.1 \
                            $(LX_TESTROOT)/bin/git $(LX_TESTROOT)/lib/libpcre2-8.so.0 $(LX_TESTROOT)/lib/libz.so.1 \
                            $(LX_TESTROOT)/bin/ss $(LX_TESTROOT)/lib/libcap.so.2 $(LX_TESTROOT)/lib/libmnl.so.0 \
                            $(LX_TESTROOT)/bin/ip $(LX_TESTROOT)/lib/libelf.so.1 $(LX_TESTROOT)/lib/libzstd.so.1)

ifeq ($(KTEST),1)
EXTRA_BOOT_FILES += $(LX_TEST_FILES)
endif

# The packages of a part of the lx toolchains ktest_lx's test_tchain installs and compiles with
# (tools/toolchain/build_toolchain.sh lxtest). Only when asked for, as it is large:
#   make KTEST=1 KTONLY=lx,lxtc TCHAIN_TEST=~/tessronos-tchain-test-$(ARCH)
TCHAIN_TEST ?=
ifneq ($(TCHAIN_TEST),)
ifeq ($(KTEST),1)
EXTRA_BOOT_FILES += $(wildcard $(TCHAIN_TEST)/tchain-*.tpk $(TCHAIN_TEST)/tchain.sh)
endif
endif

# The files of the test of the development on TessronOS (ktest_lx's test_selfdev: git under the
# person's own object, the build of the kernel there; tools/lx/selfdev_test.sh prep makes them).
# Only when asked for, as the sources and the toolchain are large (design 12.2.3):
#   make TARGET=_X64_ KTEST=1 KTONLY=lx,lxdev NET=user SELFDEV_TEST=~/tessronos-selfdev-test \
#        LX_TEST_MIRROR=~/tessronos-lx-test-mirror-build-x86_64 SYS_VOL_SIZE=3G SD_BOOT_MB=1024 sdimg
SELFDEV_TEST ?=
ifneq ($(SELFDEV_TEST),)
ifeq ($(KTEST),1)
EXTRA_BOOT_FILES += $(wildcard $(SELFDEV_TEST)/selfdev-* $(SELFDEV_TEST)/devsetup.sh)
endif
endif

# Alpine Linux のパッケージを取り寄せて入れるコマンド lxpkg(設計書 5.10.14)。make CMDS=1 で
# ほかのコマンドと一緒に実身「bin」に入る。lib/libtls で HTTPS を話し、gzip を解くのは
# outer_kernel/img/inflate.c をプログラムの側で翻訳したもの。試験用のディスクには、取り寄せ先を
# -m で変えられる試験用の作り(LXPKG.ELF)を /boot にだけ載せる(ktest_lx の lxpkg)
LXPKG_DIR      := $(TOP)/application/lxpkg
LXPKG_SRCS     := $(wildcard $(LXPKG_DIR)/*.c) $(TOP)/outer_kernel/img/inflate.c $(TOP)/lib/libts/ts_admin.c
LXPKG_FLAGS    := -DTV_USER -I$(TOP)/lib/libtls -I$(TOP)/lib/mbedtls/include '-DMBEDTLS_CONFIG_FILE="ts_tls_config.h"'
LXPKG_DEPS     := $(LXPKG_SRCS) $(LXPKG_DIR)/lxpkg.h $(TOP)/include/ts/img.h $(TOP)/include/ts/tls.h $(TLS_LIB)
LXPKG_TEST_ELF := $(UOBJ)/lxpkg.elf

$(LXPKG_TEST_ELF): $(LXPKG_DEPS) $(PSX_LIB) $(PSX_CRT) $(USER_LD)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(PSX_KCFLAGS) $(LXPKG_FLAGS) -DLXPKG_TEST $(PSX_LDFLAGS) -o $@ $(PSX_CRT) $(LXPKG_SRCS) $(TLS_LIB) $(PSX_LIBS)

ifeq ($(KTEST),1)
EXTRA_BOOT_FILES += $(LXPKG_TEST_ELF)
endif

# 標準のコマンド(設計書 5.8.7)。make CMDS=1 のとき、tools/netbsd/cmds.sh が NetBSD 11.0 と
# OpenBSD 7.9(diff)のソースを取り寄せて(初めてのときだけ。sha512・sha256 を確かめる)、
# コマンドを一つずつのプログラムに作る(既定で ~/tessronos-netbsd-cmds)。それを
# tools/netbsd/mkcmdobj.py がプログラム実身にして、実身「bin」から仮身で結ぶ。mktsfs の
# --over で、その bin が etc/def のものに代わる
CMDS      ?= 0
CMD_OUT   ?= $(HOME)/tessronos-netbsd-cmds$(if $(filter x86_64,$(ARCH)),-x64)
CMD_STAGE := $(UOBJ)/cmdstage
CMD_DONE  := $(UOBJ)/cmdstage.done
CMD_BOX   := $(TOP)/etc/def/01a0d8c4-5460-7a71-8c82-9fab0c1d5460_0.xtad
CMD_ICO   := $(TOP)/etc/def/01a0d8c4-5462-7c93-8ea4-bc1d2e3f5462.ico
CMD_STAMP := $(UOBJ)/cmds.stamp
$(shell mkdir -p $(UOBJ); [ -f $(CMD_STAMP) ] && [ "$$(cat $(CMD_STAMP))" = "$(CMDS)" ] || echo "$(CMDS)" > $(CMD_STAMP))

ifeq ($(CMDS),1)
CMD_OVER  := --over $(CMD_STAGE)
$(CMD_DONE): $(if $(filter 1,$(SSH)),$(SSH_LIB)) $(LXPKG_DEPS) $(PSX_LIB) $(PSX_CRT) $(USER_LD) $(TOP)/tools/netbsd/cmds.sh $(TOP)/tools/netbsd/mkcmdobj.py \
	     $(wildcard $(TOP)/tools/netbsd/port/*.c) $(wildcard $(TOP)/application/tsh/*) $(wildcard $(TOP)/application/tsh/bltin/*) \
	     $(PSX_HDRS) $(CMD_BOX) $(CMD_ICO)
	@echo 'CMDS $(CMD_OUT)'
	@ARCH=$(ARCH) $(if $(filter x86_64,$(ARCH)),MARCH=$(ARCH_MARCH)) OUT=$(CMD_OUT) PSX_LIB=$(PSX_LIB) PSX_CRT=$(PSX_CRT) USER_LD=$(USER_LD) $(SHARED_X) bash $(TOP)/tools/netbsd/cmds.sh all
	$(if $(filter 1,$(SSH)),@$(SHARED_X) $(CC) $(PSX_KCFLAGS) $(SSH_INC) $(PSX_LDFLAGS) -o $(CMD_OUT)/bin/ssh $(PSX_CRT) 	  $(TOP)/application/ssh/ssh.c $(SFTP_SRCS) $(TOP)/lib/libui/ui.c $(TOP)/lib/libjson/json.c $(SSH_LIB) $(TLS_LIB) $(PSX_LIBS))
	$(if $(filter 1,$(SSH)),@$(SHARED_X) sh -c "printf 'ssh\tlibssh2 and application/ssh\n' >> $(CMD_OUT)/origin.txt")
	@$(SHARED_X) $(CC) $(PSX_KCFLAGS) $(LXPKG_FLAGS) $(PSX_LDFLAGS) -o $(CMD_OUT)/bin/lxpkg $(PSX_CRT) $(LXPKG_SRCS) $(TLS_LIB) $(PSX_LIBS)
	@$(SHARED_X) sh -c "printf 'lxpkg\tapplication/lxpkg (mbed TLS of lib/mbedtls)\n' >> $(CMD_OUT)/origin.txt"
	@$(SHARED_S) python3 -I $(TOP)/tools/netbsd/mkcmdobj.py --bin $(CMD_OUT)/bin --box $(CMD_BOX) --ico $(CMD_ICO) \
	  --out $(CMD_STAGE) --origin $(CMD_OUT)/origin.txt
	@touch $@
else
CMD_OVER  :=
CMD_DONE  :=
endif

$(OBJDIR)/sysvol.img: $(CMD_DONE) $(CMD_STAMP)

cmds: $(CMD_DONE)
