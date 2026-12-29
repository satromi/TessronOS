#
# TessronOS build (non-recursive)
#
#   make TARGET=_QEMU_VIRT_            tessronos.elf
#   make TARGET=_QEMU_VIRT_ qemu       ビルドして QEMU で起動(Ctrl-A X で終了)
#   make TARGET=_QEMU_VIRT_ test       tools/qemu_run.sh で起動し、出力を検査
#   make TARGET=_QEMU_VIRT_ KTEST=1 test   カーネル内テスト(tests/ktest)を実行
#   make TARGET=_QEMU_VIRT_ KTEST=1 KTONLY=svcio NET=user test
#                                      網を slirp にし、ホストの FTP サーバへ繋ぐ試験も走らせる
#   make TARGET=_RPI5_                 tessronos.elf / tessronos.img / tessronos.map
#   make TARGET=_RPI5_ sd SD=/mnt/e    SD の FAT 区画へ配置
#   make TARGET=_RPI4_                 Raspberry Pi 4、400、Compute Module 4 の tessronos.img(ARMv8.0-A)
#   make TARGET=_RPI4_ qemu-rpi4       QEMU の raspi4b で起動(Ctrl-A X で終了)
#   make TARGET=_X64_                  x64 の tessronos.elf と UEFI のローダ BOOTX64.EFI(build_make/x64.mk)
#   make clean
#

#   make TARGET=_QEMU_VIRT_ BUILD_ID=b2 test
#       別の目的物一式で建てる。同じ木で 2 つの作業を並行させるときに使う。
#       中間の生成物は $(OBJ_ROOT)/<target><id>/ と $(OBJ_ROOT)/user_<id>/(WSL の ext4)に、
#       イメージ・パッケージ・試験用ディスクは obj/<target><id>/ に、カーネルは tessronos<id>.* に分かれる。
#       BUILD_ID の違うビルドは同時に走らせてよい(tools/mklock.sh build、docs/design/12-development.md 12.2.1)

# TessronOS の lx(カーネルのリリースの名前が -tessronos で終わる)の上では、/bin/sh は TessronOS のシェル
# tsh か無いので、レシピと $(shell) は lxpkg の bash で実行する(設計書 12.2.3)。シェルが要らないように
# /proc から読む。WSL では今までどおり /bin/sh
ifneq ($(filter %-tessronos,$(if $(wildcard /proc/sys/kernel/osrelease),$(file < /proc/sys/kernel/osrelease))),)
SHELL := /bin/bash
# システムのコマンド(CMDS=1 の grep、sed、tar など)と同じ名前の GNU のものは、lxpkg が
# /lib/lxpkg/bin に置く。ビルドはそちらを先に使う
export PATH := /lib/lxpkg/bin:$(PATH)
endif

TARGET   ?= _QEMU_VIRT_
BUILD_ID ?=
EXE_FILE := tessronos$(BUILD_ID)

# アーキテクチャは TARGET から決まる。ARCH はツールチェーンと命令セットの基準を、
# ARCH_CORE はコア依存のソースとヘッダの置き場(kernel/sysdepend/cpu/core/<ARCH_CORE>/ など)を選ぶ
# (docs/design/04-kernel.md 4.8)
ifneq ($(filter _QEMU_VIRT_ _RPI5_ _RPI4_,$(TARGET)),)
  ARCH := aarch64
else ifeq ($(TARGET),_X64_)
  ARCH := x86_64
else
  $(error unknown TARGET "$(TARGET)" (use _QEMU_VIRT_, _RPI5_, _RPI4_ or _X64_))
endif
ARCH_CORE_aarch64 := armv8a
ARCH_CORE_x86_64  := x86_64
ARCH_CORE := $(ARCH_CORE_$(ARCH))

include toolchain.mk
include common.mk
include sources.mk

ifeq ($(TARGET),_QEMU_VIRT_)
  include qemu_virt.mk
else ifeq ($(TARGET),_RPI5_)
  include rpi5.mk
else ifeq ($(TARGET),_RPI4_)
  include rpi4.mk
else ifeq ($(TARGET),_X64_)
  include x64.mk
else
  $(error unknown TARGET "$(TARGET)" (use _QEMU_VIRT_, _RPI5_, _RPI4_ or _X64_))
endif

include testagent.mk

CFLAGS  := $(CFLAGS_COMMON) $(CFLAGS_TARGET) -D$(TARGET) -DLOAD_PA_VALUE=$(LOAD_PA)
ASFLAGS := $(ASFLAGS_COMMON) -D$(TARGET)
LDFLAGS := $(LDFLAGS_COMMON) -T $(LNKFILE) -Wl,--defsym,LOAD_PA=$(LOAD_PA) \
	-Wl,-Map,$(EXE_FILE).map

OBJS := $(patsubst %.c,$(OBJDIR)/%.o,$(filter %.c,$(SRCS))) \
	$(patsubst %.S,$(OBJDIR)/%.o,$(filter %.S,$(SRCS)))
DEPS := $(OBJS:.o=.d)

# FreeType 本体と、その受けの ftsystem.c だけが「ライブラリを作る側」である。
# 使う側(outer_kernel/font/fn.c)に同じ印を付けると内部の頭を掴んでしまうので
# 付けない(設計書 16.6)
FT_LIB_OBJS := $(patsubst %.c,$(OBJDIR)/%.o,$(SRCS_FT)) \
	$(OBJDIR)/outer_kernel/font/port/ftsystem.o
$(FT_LIB_OBJS): CFLAGS += -DFT2_BUILD_LIBRARY -Wno-frame-larger-than
$(BT_MBED_OBJS): CFLAGS += $(BT_MBED_FLAGS)

# 画面を組み立てるタスク(TA_FPU)だけが呼ぶ、ベクトル演算の内側のループ。カーネルの
# ほかは浮動小数点・SIMD のレジスタを使わない(-mgeneral-regs-only)ので、このファイル
# だけその印を外す。扱うのは通常のメモリ(裏の画面と窓の画素)だけで、整列の検査
# (SCTLR_EL1.A)も切ってあるので、16 バイトのロード・ストアを 4 バイトずつに分けさせる
# -mstrict-align も外す(docs/design/10-display.md)
$(OBJDIR)/lib/libcompose/compose_simd.o: CFLAGS := $(filter-out -mgeneral-regs-only -mstrict-align,$(CFLAGS))

# LC3 の符号化(lib/liblc3)は浮動小数点で計算する。呼ぶのは TA_FPU で作った符号化のタスクだけ
# (peripheral_kernel/bt/bt_lea.c、docs/design/06-device.md 6.8)なので、このファイル群だけ
# -mgeneral-regs-only を外す。-ffreestanding と -fno-builtin も外し、fabsf・sqrtf・floorf などを
# 命令にさせる。数学の関数のライブラリは結ばず、命令にならないものは peripheral_kernel/bt/lc3_fmath.c が持つ
$(LC3_OBJS): CFLAGS := $(filter-out -mgeneral-regs-only -ffreestanding -fno-builtin,$(CFLAGS)) $(LC3_FLAGS)

# TARGET を切り替えたら再リンクする(成果物名が共通のため)
TARGET_STAMP := $(OBJ_ROOT)/target$(BUILD_ID).stamp
$(shell mkdir -p $(OBJ_ROOT); [ "$$(cat $(TARGET_STAMP) 2>/dev/null)" = "$(TARGET)$(KTEST)" ] || echo "$(TARGET)$(KTEST)" > $(TARGET_STAMP))

.PHONY: all image clean qemu gdb test sd sdimg docs-check pkg

all: $(EXE_FILE).elf $(IMAGE_TARGETS) $(EXE_FILE).lst

# 構造体オフセット(アセンブラ用)。offset.c を -S で処理して "@@name value" 行を抜き出す
OFFSET_H := $(OBJDIR)/offset.h
# 構造体の並びを決めるヘッダが変われば作り直す(TCB、T_PCPU、T_PRCSET、T_CTSK)
$(OFFSET_H): $(TOP)/kernel/sysdepend/cpu/core/$(ARCH_CORE)/offset.c \
	     $(TOP)/kernel/knlinc/kernel.h $(TOP)/kernel/knlinc/prcset.h \
	     $(TOP)/kernel/sysdepend/cpu/core/$(ARCH_CORE)/sysdepend.h $(TOP)/include/tk/syscall.h
	@mkdir -p $(dir $@)
	@echo 'GEN $@'
	@$(CC) $(filter-out -MMD -MP,$(CFLAGS)) $(INCPATH) -S -o - $< | \
	  awk '/^[ 	]*@@/ { s=$$1; sub(/^.*@@/,"",s); v=$$2; sub(/#/,"",v); print "#define " s "\t" v }' > $@

$(OBJS): $(OFFSET_H)

# NETSTACK が変われば全体を作り直す(<ts/so.h> の中身が変わるため)
NETSTACK_STAMP := $(OBJDIR)/netstack.stamp
$(shell mkdir -p $(OBJDIR); [ "$$(cat $(NETSTACK_STAMP) 2>/dev/null)" = "$(NETSTACK)" ] || echo "$(NETSTACK)" > $(NETSTACK_STAMP))
$(OBJS): $(NETSTACK_STAMP)

# NetBSD のスタック(rump カーネル)。ソースを取得し、TessronOS のツールチェーンで
# 一つのオブジェクトにする(tools/netbsd/build.sh、設計書 12.6)
ifeq ($(NETSTACK),netbsd)
NETBSD_BUILD ?= $(TOP)/tools/netbsd/build.sh
$(NETBSD_OBJ): $(NETBSD_BUILD) $(wildcard $(TOP)/peripheral_kernel/network/netbsd/rumpcomp/*.c) $(wildcard $(TOP)/peripheral_kernel/network/netbsd/rumpcomp/wg/*.c)
	@echo 'NETBSD $@'
	@OUT=$(patsubst %/,%,$(dir $(NETBSD_OBJ))) MARCH=$(ARCH_MARCH) $(if $(filter 1,$(WG)),WG=1 NBSRC=$(HOME)/netbsd/netbsd-11.0-wg$(if $(filter x86_64,$(ARCH)),-x64)) $(SHARED_X) bash $(NETBSD_BUILD) all
endif

# After the link, tools/layer_check.py looks for references from a lower layer to an upper one
# that tools/layer_allow.txt does not list (design 2.1). When there are any, the .elf is removed
# so that the next make does not take it as done. Without python3 the check is skipped
$(EXE_FILE).elf: $(OBJS) $(EXTRA_OBJS) $(LNKFILE) $(TARGET_STAMP)
	@echo 'LD  $@'
	@$(SHARED_S) $(LD) $(LDFLAGS) -o $@ $(OBJS) $(EXTRA_OBJS) -lgcc
	@$(SIZE) $@
	@if command -v python3 >/dev/null 2>&1; then \
	  python3 $(TOP)/tools/layer_check.py $(TOP)/tools/layer_allow.txt $(OBJDIR) $(CROSS)nm $(OBJS) || { rm -f $@; exit 1; }; \
	else echo 'LAYER skipped: no python3'; fi

$(EXE_FILE).img: $(EXE_FILE).elf
	@echo 'IMG $@'
	@$(OBJCOPY) -O binary $< $@

$(EXE_FILE).lst: $(EXE_FILE).elf
	@$(OBJDUMP) -d -S $< > $@

image: $(EXE_FILE).img

qemu: $(EXE_FILE).elf
	$(QEMU) $(QEMU_FLAGS) -serial mon:stdio -kernel $<

gdb: $(EXE_FILE).elf
	$(QEMU) $(QEMU_FLAGS) -serial mon:stdio -kernel $< -s -S

ifeq ($(KTEST),1)
# 上限であって普段の所要ではない。1 コアの TCG では索引の深い試験だけで
# 200 秒近くかかるため、そこに合わせてある
# QMP 係: 試験が USB 機器の抜き差しや鍵の押下を頼む(tools/qemu_qmp.py)
TEST_EXPECT := -t $(TEST_TMO) -e "KTEST SUMMARY" -f "FAIL" -q $(TOP)/tools/qemu_qmp.py
# 区画表(GPT)を持つ試験用ディスク。ブロックデバイスの試験が使う
TEST_DISK  := $(OUTDIR)/test_disk.img
TEST_DISK_MB ?= 256
# TEST_DISK_ROOM=N: the test disk is written as a card written with a smaller image has it, N MB
# past its tables, the system volume's partition last, so that the start grows it (design 7.7)
TEST_DISK_ROOM ?= 0
TEST_DISK_STAMP := $(OBJDIR)/testdisk.stamp
$(shell mkdir -p $(OBJDIR); [ -f $(TEST_DISK_STAMP) ] && [ "$$(cat $(TEST_DISK_STAMP))" = "$(TEST_DISK_ROOM)" ] || echo "$(TEST_DISK_ROOM)" > $(TEST_DISK_STAMP))
# USB の大容量記憶の試験が使う。usb_disk.img は MBR と FAT32 の区画を持ち
# SuperSpeed の口に(usbss。ktest_svcio が最後に抜く)、usb_disk2.img は空で High-Speed だけの二台目の制御器に、
# usb_disk3.img は空でハブの先(Full-Speed)に挿す(usbfs。ktest_usb と ktest_svcio が抜いて差し直すので、
# 中身は -blockdev で機器と別に持ち、機器を消しても残す)
USB_DISK   := $(OUTDIR)/usb_disk.img
USB_DISK2  := $(OUTDIR)/usb_disk2.img
USB_DISK3  := $(OUTDIR)/usb_disk3.img
# 区画表の無い媒体(スーパーフロッピー形式)。usb_sf32.img は34MBのFAT32、
# usb_fd.img は1.44MBのフロッピーの形のFAT12で、どちらもセクタ0がブート
# セクタ。二台目の制御器の3番と4番の口(High-Speed)に挿す
USB_DISK4  := $(OUTDIR)/usb_sf32.img
USB_DISK5  := $(OUTDIR)/usb_fd.img
# SDカード(sdhci-pciに挿す)。RPi5のカードと同じ作り(mksd.py、試験用の区画付き)で、
# 4GBのSDHCに見えるよう後ろを疎に伸ばす(控えのGPTは、実機のカードに焼いたときと同じく途中に残る)。
# ktest_sdが大きさと区画と読み書きを確かめる
SD_CARD    := $(OUTDIR)/sd_card.img
SD_CARD_SECTORS := 8388608
# SD_EMMC=1: 同じ像を SD カードではなく eMMC(QEMU の emmc)として挿す。
# Compute Module 5 の eMMC と同じ MMC の初期化(sdhci.c)を ktest_sd で通す。
# xPack の QEMU 9.2 の emmc は -device で挿せないので、そのときは Windows の
# QEMU(10.0 以降。NET=user と同じく QEMU_WIN)を使い、QMP 係も Windows の Python で走らせる
ifeq ($(SD_EMMC),1)
SD_DEVICE  := emmc
# 制御器の能力に8本のデータ線(ビット18)を足し、Compute Module 5 と同じく8ビットの幅に切り替えさせる
SD_HOST_OPT := ,capareg=0x057c34b4
QEMU_WIN ?= /mnt/c/Program Files/qemu/qemu-system-aarch64.exe
ifeq ($(shell "$(QEMU)" -device help 2>/dev/null | tr -d '\r' | grep -c 'name "emmc"'),0)
QEMU     := $(QEMU_WIN)
HOST_PY  ?= $(shell command -v python.exe || command -v py.exe)
endif
else
SD_DEVICE  := sd-card
endif
# NET=user で網をQEMUの利用者モード(slirp)にする。ホストは 10.0.2.2 に見え、
# DHCP が 10.0.2.15 を配る。試験用の FTP サーバ(tools/ftpd.py)をホストの
# 127.0.0.1:$(FTP_PORT) に QEMU の前に起こし、後で止める。$(FTP_DIR) を配る。
# ktest_svcio がそこへ繋ぐ(make ... KTONLY=svcio NET=user test)。
# QEMU に利用者モードの網(libslirp)が組み込まれている必要がある。xPack の
# QEMU 9.2 には無いので、そのときは Windows の QEMU(QEMU_WIN)を WSL から
# 使い、FTP サーバと QMP 係も Windows の Python(HOST_PY)で走らせる。
# 網の両端が Windows のループバックに揃い、PASV の口もそのまま届く
# (tools/qemu_run.sh)。QEMU=... で組み込まれたものを指してもよい。
# 既定は他の試験機と混ざらないマルチキャストの網で、FTP の試験は飛ばす
NET      ?=
FTP_PORT ?= 2121
# FTP の能動の口: 試験機は FTP_ACT_PORT で待ち受け、QEMU がホストの
# 127.0.0.1:FTP_ACT_HOST からそこへ繋ぐ(hostfwd)。ホストから 10.0.2.15 へは
# 届かないので、サーバは PORT・EPRT が言う所の代わりにそこへ繋ぐ(--active-via)
FTP_ACT_PORT ?= 2020
FTP_ACT_HOST ?= 2122
FTP_DIR  := $(OUTDIR)/ftp
# マイクロスクリプトの網の試験のための HTTP サーバ(tools/httpd_test.py): ホストの
# 127.0.0.1:$(HTTP_PORT) が JSON で、その次の口がイベントの流れで答える。ftpd.py が一緒に起こす
HTTP_PORT ?= 2180
# IPv6 の試験の折り返しサーバ: ftpd.py がホストの [::1]:$(ECHO6_PORT) で受けたものを送り返す。
# 利用者モードの網は IPv4 とともに IPv6 も持ち(ipv4=on,ipv6=on。ipv6=on だけでは IPv4 が切られる)、ルータ広告で fec0::/64 を配り、試験機からの
# [fec0::2] をホストの ::1 に繋ぐ。ktest_so がそこへ繋ぐ
ECHO6_PORT ?= 2190
# the group v8 (tests/ktest/ktest_v8*.c): what is given to make for it goes to every file of it
V8_OBJS := $(patsubst $(TOP)/%.c,$(OBJDIR)/%.o,$(wildcard $(TOP)/tests/ktest/ktest_v8*.c))
ifeq ($(NET),user)
QEMU_WIN ?= /mnt/c/Program Files/qemu/qemu-system-aarch64.exe
ifneq ($(shell "$(QEMU)" -M none -netdev help 2>/dev/null | tr -d '\r' | grep -x user),user)
QEMU     := $(QEMU_WIN)
HOST_PY  ?= $(shell command -v python.exe || command -v py.exe)
endif
TEST_NETDEV := -netdev user,id=n0,ipv4=on,ipv6=on,hostfwd=tcp:127.0.0.1:$(FTP_ACT_HOST)-:$(FTP_ACT_PORT)
TEST_SERVER := -s "$(or $(HOST_PY),python3) $(TOP)/tools/ftpd.py --exit-on-eof --port $(FTP_PORT) --pasv-address 10.0.2.2 --active-via 127.0.0.1:$(FTP_ACT_HOST) --http $(HTTP_PORT) --echo6 $(ECHO6_PORT) $(FTP_DIR)"
$(OBJDIR)/tests/ktest/ktest_svcio.o: CFLAGS += -DKT_FTP_PORT=$(FTP_PORT)
$(OBJDIR)/tests/ktest/ktest_ms.o: CFLAGS += -DKT_HTTP_PORT=$(HTTP_PORT)
$(OBJDIR)/tests/ktest/ktest_xfc.o: CFLAGS += -DKT_FTP_PORT=$(FTP_PORT) -DKT_FTP_ACT_PORT=$(FTP_ACT_PORT)
# the sshd on the host the test of SFTP goes to (tools/ssh/sshd_host.sh)
ifeq ($(SSH),1)
$(OBJDIR)/tests/ktest/ktest_xfc.o: CFLAGS += -DKT_SSH_PORT=2222
$(OBJDIR)/tests/ktest/ktest_psx.o: CFLAGS += -DKT_SSH_PORT=2222
endif
$(V8_OBJS): CFLAGS += -DKT_NET_USER=1
$(OBJDIR)/tests/ktest/ktest_lx.o: CFLAGS += -DKT_NET_USER=1
# ktest_so は利用者モードの網があれば、DHCP と名前の問い合わせと時刻合わせ、IPv6 のアドレスの自動設定と
# AAAA とホストへの IPv6 の接続も確かめる
$(OBJDIR)/tests/ktest/ktest_so.o: CFLAGS += -DKT_NET_USER=1 -DKT_ECHO6_PORT=$(ECHO6_PORT)
# KT_WT_HOST=<address>: test_blink_webtransport opens the page of tools/browser/wt_echo_server.py
# (tessron-chromium) run on the host at that address, as the machine reaches it (WSL: its own address)
ifneq ($(KT_WT_HOST),)
$(V8_OBJS): CFLAGS += -DKT_WT_HOST='"$(KT_WT_HOST)"'
endif
# KT_SITE=<URL>: ktest_v8 only opens that page with the browser and takes the screen
# (a site looked at on its own, BUILD_ID of its own)
ifneq ($(KT_SITE),)
$(V8_OBJS): CFLAGS += -DKT_SITE='"$(KT_SITE)"'
# KT_SITE_WAIT=<ms>: the second screen that long after the first (3000 when not given)
ifneq ($(KT_SITE_WAIT),)
$(V8_OBJS): CFLAGS += -DKT_SITE_WAIT=$(KT_SITE_WAIT)
endif
# KT_SITE_CLICK=<x>,<y>[,<x>,<y>...]: after the first screen, the left button pressed and let go at
# those points of the screen (one each 4 s), and the screen taken after each (SITEC1.PPM...)
ifneq ($(KT_SITE_CLICK),)
$(V8_OBJS): CFLAGS += -DKT_SITE_CLICK=$(KT_SITE_CLICK)
endif
endif
else
ifneq ($(filter %.exe,$(QEMU)),)
# Windows の QEMU(SD_EMMC=1 のとき)はマルチキャストの口に入れないので、外へ出ない利用者モードの網にする
TEST_NETDEV := -netdev user,id=n0,restrict=on
else
TEST_NETDEV := -netdev socket,id=n0,mcast=230.0.0.1:12345
endif
TEST_SERVER :=
endif
# KT_V8=<name>,<name>: ktest_v8 runs only those of its tests (make ... KT_V8=test_blink_media)
ifneq ($(KT_V8),)
$(V8_OBJS): CFLAGS += -DKT_V8='"$(KT_V8)"'
endif
# KT_BR_WAIT=<s>: ktest_v8 waits that long for the browser to be ready (120 s if not given; for a slow CPU)
ifneq ($(KT_BR_WAIT),)
$(V8_OBJS): CFLAGS += -DKT_BR_WAIT=$(KT_BR_WAIT)
endif
# KT_BR_GPU=1: ktest_v8 starts the browser rastering the page on the GPU, softpipe too (its line gpu=on)
ifeq ($(KT_BR_GPU),1)
$(V8_OBJS): CFLAGS += -DKT_BR_GPU=1
endif
# NET と FTP_PORT(と KT_SITE・KT_SITE_WAIT・KT_SITE_CLICK・KT_V8)が変われば、それを見る試験(ktest_svcio・ktest_xfc・ktest_ms・ktest_v8)を作り直す
NET_STAMP := $(OBJDIR)/net.stamp
$(shell mkdir -p $(OBJDIR); [ "$$(cat $(NET_STAMP) 2>/dev/null)" = "$(NET):$(FTP_PORT):$(FTP_ACT_PORT):$(KT_SITE):$(KT_SITE_WAIT):$(KT_SITE_CLICK):$(KT_V8):$(KT_BR_GPU):$(KT_BR_WAIT):$(KT_WT_HOST)" ] || echo "$(NET):$(FTP_PORT):$(FTP_ACT_PORT):$(KT_SITE):$(KT_SITE_WAIT):$(KT_SITE_CLICK):$(KT_V8):$(KT_BR_GPU):$(KT_BR_WAIT):$(KT_WT_HOST)" > $(NET_STAMP))
$(OBJDIR)/tests/ktest/ktest_svcio.o $(OBJDIR)/tests/ktest/ktest_xfc.o $(OBJDIR)/tests/ktest/ktest_ms.o $(V8_OBJS) $(OBJDIR)/tests/ktest/ktest_so.o: $(NET_STAMP)
# force-legacy=false: virtio-mmio を現行仕様(version 2)にする
# 二つ目のシリアルポート(serb)は何にも繋がず、試験が UART の折り返しで使う
TEST_DRIVE := -serial null \
		      -global virtio-mmio.force-legacy=false -drive file=$(TEST_DISK),if=none,format=raw,id=hd0 -device virtio-blk-device,drive=hd0 \
		      $(TEST_NETDEV) -device virtio-net-device,netdev=n0 \
		      -device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0,port=1,id=kbd1 -device usb-tablet,bus=xhci.0,port=2,id=tab1 \
		      -drive file=$(USB_DISK),if=none,format=raw,id=usbdisk -device usb-storage,bus=xhci.0,port=3,drive=usbdisk,id=usbss \
		      -device usb-hub,bus=xhci.0,port=4,id=hub1 \
		      -audiodev none,id=snd0 -device usb-audio,bus=xhci.0,port=4.1,audiodev=snd0,id=aud1 \
		      -blockdev driver=file,filename=$(USB_DISK3),node-name=usbdisk3f -blockdev driver=raw,file=usbdisk3f,node-name=usbdisk3 -device usb-storage,bus=xhci.0,port=4.2,drive=usbdisk3,removable=on,id=usbfs \
		      -device usb-mouse,bus=xhci.0,port=4.3,id=hpm \
		      -device qemu-xhci,id=xhci2,p3=0 -drive file=$(USB_DISK2),if=none,format=raw,id=usbdisk2 -device usb-storage,bus=xhci2.0,port=1,drive=usbdisk2 \
		      -device usb-kbd,bus=xhci2.0,port=2,id=hpk 		      -drive file=$(USB_DISK4),if=none,format=raw,id=usbdisk4 -device usb-storage,bus=xhci2.0,port=3,drive=usbdisk4 		      -drive file=$(USB_DISK5),if=none,format=raw,id=usbdisk5 -device usb-storage,bus=xhci2.0,port=4,drive=usbdisk5 \
		      -device bochs-display \
		      -drive file=$(SD_CARD),if=none,format=raw,id=sdcard -device sdhci-pci,sd-spec-version=3$(SD_HOST_OPT) -device $(SD_DEVICE),drive=sdcard
TEST_DEPS  := $(TEST_DISK) $(USB_DISK) $(USB_DISK2) $(USB_DISK3) $(USB_DISK4) $(USB_DISK5) $(SD_CARD)
# BTRON の CD-ROM の像(tools/tests/mkbtcd.py、設計書 11.9)。起動時には挿さず、ktest_btcd が
# QMP 係に頼んで USB の CD-ROM 装置として挿し(drive_add の media=cdrom と usb-storage、ハブの 4.4)、
# 試験の後で抜く。ほかの試験が数える USB の機器はそのまま
BTCD_IMG   := $(OUTDIR)/btcd.iso
TEST_DEPS  += $(BTCD_IMG)
$(OBJDIR)/tests/ktest/ktest_btcd.o: CFLAGS += -DKT_BTCD_IMG='"$(abspath $(BTCD_IMG))"'
# iob の群(ktest_iob.c)が使うディスクの名前と、抜き差しの試験の FAT のイメージ(-DKT_IOB_FAT=... -DKT_IOB_PULL=... など)。既定は無し
KT_IOB_CFLAGS ?=
$(OBJDIR)/tests/ktest/ktest_iob.o: CFLAGS += $(KT_IOB_CFLAGS)
# 多くのディスクと区画の試験(ktest_vols、docs/design 7.6)の USB ディスク 4 台(tools/tests/mkvoldisk.py)。
# 起動時には挿さず、試験が QMP 係に頼んでハブの 4.5〜4.8 に挿し、抜き差しを繰り返して、最後に抜く
VOL_DIR    := $(OUTDIR)/vols
VOL_STAMP  := $(VOL_DIR)/vola.img
TEST_DEPS  += $(VOL_STAMP)
# KT_VOL_DIR: where the QEMU that runs the test finds them, when not where they were built (a copy on C:)
KT_VOL_DIR ?= $(abspath $(VOL_DIR))
$(OBJDIR)/tests/ktest/ktest_vols.o: CFLAGS += -DKT_VOL_DIR='"$(KT_VOL_DIR)"'
$(OBJDIR)/tests/ktest/ktest_grow.o: CFLAGS += -DKT_VOL_DIR='"$(KT_VOL_DIR)"'
ifeq ($(TARGET),_QEMU_VIRT_)
$(OBJDIR)/tests/ktest/ktest_sd.o: CFLAGS += -DKT_SD_SECTORS=$(SD_CARD_SECTORS) -DKT_SD_EMMC=$(if $(filter 1,$(SD_EMMC)),1,0)
# SD_EMMC が変われば、それを見る ktest_sd を作り直す
SD_EMMC_STAMP := $(OBJDIR)/sdemmc.stamp
$(shell mkdir -p $(OBJDIR); [ -f $(SD_EMMC_STAMP) ] && [ "$$(cat $(SD_EMMC_STAMP))" = "$(SD_EMMC)" ] || echo "$(SD_EMMC)" > $(SD_EMMC_STAMP))
$(OBJDIR)/tests/ktest/ktest_sd.o: $(SD_EMMC_STAMP)
endif
# KTONLY(走らせる群)が変われば、KT_ONE を読む試験(群を選ぶ ktest_main と、
# 群の中で試験を選ぶもの)を作り直す。読むファイルはソースから探す
KTONLY_STAMP := $(OBJDIR)/ktonly.stamp
$(shell mkdir -p $(OBJDIR); [ -f $(KTONLY_STAMP) ] && [ "$$(cat $(KTONLY_STAMP))" = "$(KTONLY)" ] || echo "$(KTONLY)" > $(KTONLY_STAMP))
KT_ONE_OBJS := $(patsubst $(TOP)/%.c,$(OBJDIR)/%.o,$(shell grep -l KT_ONE $(TOP)/tests/ktest/*.c))
$(KT_ONE_OBJS): $(KTONLY_STAMP)
# 時計が合っていない機械(電池の無いRPi5)では、試験がビルドした時刻に合わせてから実身の群を走らせる
$(OBJDIR)/tests/ktest/ktest_main.o: CFLAGS += -DKT_BUILD_UNIX=$(shell date +%s)
ifeq ($(NET),user)
TEST_DEPS  += $(FTP_DIR)/KTEST.TXT $(FTP_DIR)/RATE.BIN

$(FTP_DIR)/KTEST.TXT:
	@mkdir -p $(dir $@)
	@printf 'TessronOS FTP test file\n' > $@

# ktest_svcio がホストからの TCP の速さを測るのに受け取る 16MB
$(FTP_DIR)/RATE.BIN:
	@mkdir -p $(dir $@)
	@head -c 16777216 /dev/zero > $@

# ktest_lx の lxpkg が取り寄せる Alpine Linux のミラーの写し(tools/lx/testmirror.py が作る)。
# あればホストの試験用 HTTP サーバ(tools/httpd_test.py)が /alpine… で配る。ないときその試験は飛ぶ
LX_TEST_MIRROR ?= $(HOME)/tessronos-lx-test-mirror-$(ARCH)
ifneq ($(wildcard $(LX_TEST_MIRROR)/alpine),)
TEST_DEPS  += $(FTP_DIR)/alpine.stamp

$(FTP_DIR)/alpine.stamp: $(shell find $(LX_TEST_MIRROR) -type f 2>/dev/null)
	@mkdir -p $(dir $@)
	@rm -rf $(FTP_DIR)/alpine $(FTP_DIR)/alpine-badidx $(FTP_DIR)/alpine-badapk
	@cp -r $(LX_TEST_MIRROR)/alpine $(LX_TEST_MIRROR)/alpine-badidx $(LX_TEST_MIRROR)/alpine-badapk $(FTP_DIR)/
	@touch $@
endif
endif
else
TEST_EXPECT := -t 10 -e "TessronOS usermain: done"
TEST_DRIVE :=
TEST_DEPS  :=
TEST_SERVER :=
endif

# 利用者プログラム(プロセスとして起動する ELF)
USER_DIR  := $(TOP)/application/hello
USER_ELF  := $(UOBJ)/hello.elf
USER_SRCS := $(USER_DIR)/$(UARCH_DIR)crt0.S $(USER_DIR)/$(UARCH_DIR)svc_stub.S $(USER_DIR)/hello.c
USER_LD   := $(TOP)/etc/linker/$(USER_LD_DIR)/program.ld
# 利用者のプログラムが読むヘッダ。構造体の形(依頼や事象の大きさ)が変われば、
# 利用者のプログラムも作り直す
APP_HDRS  := $(wildcard $(TOP)/include/ts/*.h) $(wildcard $(TOP)/include/tk/*.h)

$(USER_ELF): $(APP_HDRS) $(USER_SRCS) $(USER_LD)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ARCHFLAGS) $(UARCH_NOFP) -fno-builtin -fno-stack-protector \
	  -ffreestanding -nostdlib -nostartfiles -static -Os -g \
	  -I$(TOP)/include -T $(USER_LD) -Wl,--build-id=none \
	  -o $@ $(USER_SRCS)

$(USB_DISK): $(TOP)/tools/mkusbdisk.py $(TOP)/tools/mkfat.py
	@mkdir -p $(dir $@)
	@python3 $(TOP)/tools/mkusbdisk.py $@ 40

$(VOL_STAMP): $(TOP)/tools/tests/mkvoldisk.py $(TOP)/tools/mkfat.py $(TOP)/tools/mkdisk.py
	@mkdir -p $(VOL_DIR)
	@python3 $(TOP)/tools/tests/mkvoldisk.py $(VOL_DIR)

$(BTCD_IMG): $(TOP)/tools/tests/mkbtcd.py
	@mkdir -p $(dir $@)
	@python3 $(TOP)/tools/tests/mkbtcd.py $@

$(USB_DISK4): $(TOP)/tools/mkfat.py
	@mkdir -p $(dir $@)
	@python3 $(TOP)/tools/mkfat.py make 32 $@ 34816

$(USB_DISK5): $(TOP)/tools/mkfat.py
	@mkdir -p $(dir $@)
	@python3 $(TOP)/tools/mkfat.py make floppy $@

$(USB_DISK2) $(USB_DISK3):
	@mkdir -p $(dir $@)
	@dd if=/dev/zero of=$@ bs=1048576 count=4 2>/dev/null

# システムの書体と壁紙。etc/font/ と etc/wall/ のファイルは、起動時に取り込まず、
# ビルドのときに実身として載せる: メタデータとレコード0は tools/mkobj.py def で
# etc/def に作ってあり、ここではファイルそのものをレコード1(obj/rec/sys/{uuid}_1.bin)
# にする(設計書 18.20)。Noto と DejaVu Sans Mono の書体とライセンス文は git で管理し、
# ほかの書体(koganei)は etc/font に置くだけで管理しない。
# TEST_FONTS は書体箱に入れず、試験用ディスクの /boot にファイルのまま載せる
# (koganei.ttf は出どころとライセンスが分からないので、TrueType の試験 ktest_fn だけが読む)
TEST_FONTS ?= $(wildcard $(TOP)/etc/font/koganei.ttf)
SYS_FILES ?= $(filter-out $(TEST_FONTS),$(wildcard $(TOP)/etc/font/*.ttf) $(wildcard $(TOP)/etc/font/*.otf) \
	     $(wildcard $(TOP)/etc/wall/*.PIC))
SYS_RECS  := $(UOBJ)/rec/sys.stamp

$(SYS_RECS): $(SYS_FILES) $(TOP)/tools/mkobj.py
	@rm -rf $(UOBJ)/rec/sys
	@python3 $(TOP)/tools/mkobj.py rec $(UOBJ)/rec/sys $(SYS_FILES)
	@touch $@

# カラー絵文字の書体 etc/font/Noto-COLRv1.ttf(Noto Color Emoji の COLR v1 版)を、
# tools/emoji/sources.txt のリリースから取得する(設計書 10.3.2)。ファイルは git で管理し、
# このターゲットはファイルを新しいリリースに更新するときに使う
emoji-font:
	@bash $(TOP)/tools/emoji/build.sh
.PHONY: emoji-font

# 試験用の記録。etc/xtad/ に .XTD を置くと試験用ディスクに載り、
# ktest_tv が読んで画面に出す(設計書 17.5)
KTEST_XTAD ?= $(wildcard $(TOP)/etc/xtad/*.xtad) $(wildcard $(TOP)/etc/xtad/*.json) $(wildcard $(TOP)/etc/xtad/*.png) $(wildcard $(TOP)/etc/xtad/*.ico) \
	      $(wildcard $(TOP)/etc/xtad/*.bin)

# 定義実身。etc/def/ のメタデータとレコード0がそのままシステムの実身の置き場に載る(設計書 18.15)
KTEST_DEF ?= $(wildcard $(TOP)/etc/def/*.json) $(wildcard $(TOP)/etc/def/*.xtad) $(wildcard $(TOP)/etc/def/*.ico)

# 利用者プログラムの共通部分(lib/libts)と、それで作る小物
LIBTS_SRCS := $(TOP)/lib/libts/$(UARCH_DIR)crt0.S $(TOP)/lib/libts/$(UARCH_DIR)svc_stub.S $(TOP)/lib/libts/libc.c \
	      $(TOP)/lib/libts/ts_face.c $(TOP)/lib/libts/ts_random.c $(TOP)/lib/libts/ts_admin.c
CLOCK_ELF  := $(UOBJ)/clock.elf
# 時計のプログラム実身のレコード1。メタデータとレコード0は etc/def にある(設計書 18.20)
CLOCK_REC  := $(UOBJ)/rec/01a0d8c4-5212-7a19-8d63-e04b5c9f2a71_1.bin

$(CLOCK_ELF): $(APP_HDRS) $(LIBTS_SRCS) $(TOP)/application/clock/clock.c $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ARCHFLAGS) $(UARCH_NOFP) -fno-builtin -fno-stack-protector \
	  -ffreestanding -nostdlib -nostartfiles -static -Os -g \
	  -I$(TOP)/include -I$(TOP)/config -T $(USER_LD) -Wl,--build-id=none \
	  -o $@ $(LIBTS_SRCS) $(TOP)/application/clock/clock.c

$(CLOCK_REC): $(CLOCK_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

# コンソールとシリアル通信の小物。どちらも行の窓(application/lterm)で描く。端末の画面(lt_vt.c)と
# かな漢字変換(lt_ime.c)、ポインタでの選択とトレー(lt_clip.c)はコード編集と共通。擬似端末でのプログラムの起動(lt_pty.c)は POSIX の
# レイヤの呼出し(lib/libposix の psx_stub.S)を使うので、それを結ぶコンソールとコード編集だけが結ぶ。
# プログラム実身のレコード1で、メタデータとレコード0は etc/def にある(設計書 16.5.16)
LTERM_SRCS  := $(addprefix $(TOP)/application/lterm/,lterm.c lt_vt.c lt_ime.c lt_clip.c)
# 起動するプログラムの HOME は起動した人の本人の実身(lib/libts/ts_home.c)
LTERM_PTY_SRCS := $(TOP)/application/lterm/lt_pty.c $(TOP)/lib/libts/ts_home.c
CONSOLE_ELF := $(UOBJ)/console.elf
CONSOLE_REC := $(UOBJ)/rec/01a0d8c4-5219-7c3e-8a41-2f6b9d0e5c11_1.bin
SERIAL_ELF  := $(UOBJ)/serial.elf
SERIAL_REC  := $(UOBJ)/rec/01a0d8c4-521a-7d52-9b17-4e8c2a6f0d23_1.bin
APP_CFLAGS  := $(ARCHFLAGS) $(UARCH_NOFP) -fno-builtin -fno-stack-protector \
	  -ffreestanding -nostdlib -nostartfiles -static -Os -g \
	  -I$(TOP)/include -I$(TOP)/config -T $(USER_LD) -Wl,--build-id=none

# コンソールは、いまいる箱と名前でのプログラムの実行(con_box.c・con_job.c)、
# かな漢字変換の入力(con_ime.c)を持つ。実身のメタデータは lib/libjson で読む(設計書 16.5.19)
CONSOLE_SRCS := $(addprefix $(TOP)/application/console/,console.c con_box.c con_job.c con_ime.c) \
		$(LTERM_PTY_SRCS) $(TOP)/lib/libjson/json.c $(TOP)/lib/libposix/$(UARCH_DIR)psx_stub.S

$(CONSOLE_ELF): $(APP_HDRS) $(LIBTS_SRCS) $(LTERM_SRCS) $(CONSOLE_SRCS) $(TOP)/application/console/console.h \
		$(TOP)/application/lterm/lterm.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(APP_CFLAGS) -o $@ $(LIBTS_SRCS) $(LTERM_SRCS) $(CONSOLE_SRCS)

# コマンド(窓を持たずコンソールで動くプログラム。実身 bin に仮身がある、設計書 16.5.19)。hello は application/hello を HELLO_CMD で建てた版で、
# 引数を文字で受ける(/boot の HELLO.ELF と init は元のまま)
HELLO_CMD_ELF := $(UOBJ)/hello_cmd.elf
HELLO_CMD_REC := $(UOBJ)/rec/01a0d8c4-5462-7c93-8ea4-bc1d2e3f5462_1.bin

$(HELLO_CMD_ELF): $(APP_HDRS) $(USER_SRCS) $(USER_LD)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ARCHFLAGS) $(UARCH_NOFP) -fno-builtin -fno-stack-protector \
	  -ffreestanding -nostdlib -nostartfiles -static -Os -g -DHELLO_CMD \
	  -I$(TOP)/include -T $(USER_LD) -Wl,--build-id=none \
	  -o $@ $(USER_SRCS)

$(HELLO_CMD_REC): $(HELLO_CMD_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(HELLO_CMD_REC)

$(SERIAL_ELF): $(APP_HDRS) $(LIBTS_SRCS) $(LTERM_SRCS) $(TOP)/application/serial/serial.c \
		$(TOP)/application/lterm/lterm.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(APP_CFLAGS) -o $@ $(LIBTS_SRCS) $(LTERM_SRCS) $(TOP)/application/serial/serial.c

# プログラムの TLS(マイクロスクリプトの HTTPS が使う)
include tls.mk

# マイクロスクリプト: 図形を舞台に台本を動かすアプリ。浮動小数と C ライブラリ(newlib)を使うので
# -mgeneral-regs-only を外し、libm・libc を結ぶ。プログラム実身のレコード1(設計書 17.15)
# 〈機能〉の項目の登録と呼出し(lib/libtv/tv_func.c)と中身の読み(lib/libshc)は TV_USER で結ぶ
# ほかのプログラムのウインドウの部品の操作は lib/libtacl(ts/tacl.h)
MS_DIR      := $(TOP)/application/microscript
MS_SRCS     := $(MS_DIR)/$(UARCH_DIR)ms_co.S $(MS_DIR)/ms_libc.c $(MS_DIR)/ms_xml.c $(MS_DIR)/ms_fig.c 	       $(MS_DIR)/ms_lex.c $(MS_DIR)/ms_parse.c $(MS_DIR)/ms_run.c $(MS_DIR)/ms_rtlib.c 	       $(MS_DIR)/ms_stage.c $(MS_DIR)/ms_main.c $(MS_DIR)/ms_jis.c $(MS_DIR)/ms_vobj.c $(MS_DIR)/ms_shared.c $(MS_DIR)/ms_ime.c $(MS_DIR)/ms_net.c $(MS_DIR)/ms_win.c $(TOP)/lib/libjson/json.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libtv/tv_func.c $(TOP)/lib/libtv/tv_win.c $(TOP)/lib/libtacl/tacl.c $(TOP)/lib/libshc/shc_rt.c $(TOP)/lib/libshc/shc_wr.c $(TOP)/lib/libshc/shc_rd.c $(TOP)/lib/libshc/shc_req.c $(TOP)/lib/libuuid/uuidtext.c
# lib/libts の libc.c は使わない: 同じ関数を newlib が持ち、最適化すると自分を呼ぶ
MS_LIBTS    := $(TOP)/lib/libts/$(UARCH_DIR)crt0.S $(TOP)/lib/libts/$(UARCH_DIR)svc_stub.S $(TOP)/lib/libts/ts_random.c \
	       $(TOP)/lib/libts/ts_admin.c
ifneq ($(UARCH_LIBC),)
MS_LIBTS    += $(UARCH_LIBC)
endif
MS_ELF      := $(UOBJ)/microscript.elf
MS_REC      := $(UOBJ)/rec/01a0d8c4-521b-7e63-8c28-5f9d3b7a1e34_1.bin
MS_CFLAGS   := $(ARCHFLAGS) $(UARCH_FP) -fno-stack-protector -O2 -g -DCHK_TKERNEL_CONST 	       -nostdlib -nostartfiles -static 	       -I$(TOP)/include -I$(TOP)/config -T $(USER_LD) -Wl,--build-id=none

$(MS_ELF): $(APP_HDRS) $(MS_LIBTS) $(MS_SRCS) $(MS_DIR)/ms.h $(MS_DIR)/ms_run.h $(USER_LD) $(TOP)/include/ts/svc.h $(TLS_LIB)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(MS_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(MS_SRCS) $(TLS_LIB) -lm -lc -lgcc

$(MS_REC): $(MS_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

# 書庫(BPK)・LH5・二進 TAD を読む部分(lib/libbpk、include/ts/bpk.h)。系の呼出しをせず、
# 書庫管理が結ぶ。LH5 の復号(bpk_lh5.c)と二進 TAD の読み書きはカーネルの試験も結ぶ(設計書 17.16)。
# 実時間制御TADの要素とセグメントの表は bpk_rt.c(設計書 15.7)
LIBBPK_DIR  := $(TOP)/lib/libbpk
LIBBPK_SRCS := $(LIBBPK_DIR)/bpk_arc.c $(LIBBPK_DIR)/bpk_lh5.c $(LIBBPK_DIR)/bpk_tad.c $(LIBBPK_DIR)/bpk_png.c \
	       $(LIBBPK_DIR)/bpk_tron.c $(LIBBPK_DIR)/bpk_jis.c $(LIBBPK_DIR)/bpk_util.c $(LIBBPK_DIR)/bpk_fax.c \
	       $(LIBBPK_DIR)/bpk_rt.c $(LIBBPK_DIR)/bpk_lh5e.c $(LIBBPK_DIR)/bpk_pack.c

# 書庫管理: 仮身で結ばれた実身のまとまりを BTRON の書庫の書籍にまとめ、取り出すアプリ。取り込んだ
# .bpk の実身も開いて取り出す。書庫の書き出しと LH5 の符号化は lib/libbpk(bpk_pack.c、bpk_lh5e.c)、
# xmlTAD から二進 TAD へは lib/libbtbk/btbk_tad.c、取り出しは unp_obj.c(ファイル変換も結ぶ)。
# newlib を使う。プログラム実身のレコード1(設計書 11.20)
ARC_CFLAGS  := $(MS_CFLAGS) -Wall -Wno-unused-parameter
ARC_DIR     := $(TOP)/application/archive
ARC_SRCS    := $(ARC_DIR)/arc_main.c $(ARC_DIR)/arc_pack.c $(ARC_DIR)/unp_libc.c $(ARC_DIR)/unp_obj.c \
	       $(LIBBPK_SRCS) $(TOP)/lib/libbtbk/btbk_tad.c $(TOP)/lib/libjson/json.c $(TOP)/lib/libui/ui.c
ARC_ELF     := $(UOBJ)/archive.elf
ARC_REC     := $(UOBJ)/rec/01a0d8c4-5370-7a71-8e82-9fab0c1d7070_1.bin

$(ARC_ELF): $(APP_HDRS) $(MS_LIBTS) $(ARC_SRCS) $(ARC_DIR)/arc.h $(ARC_DIR)/unp.h $(TOP)/include/ts/bpk.h \
	    $(TOP)/include/ts/btbk.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ARC_CFLAGS) -o $@ $(MS_LIBTS) $(ARC_SRCS) -lc -lgcc

$(ARC_REC): $(ARC_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(ARC_REC)

# バックアップ: BTRON のバックアップ書庫に実身を保存し、そこから復帰する小物。書庫の形式は
# lib/libbtbk、TAD の読み書きと TRON コードは lib/libbpk、巻のファイル名は lib/libxfu。
# プログラム実身のレコード1(設計書 17.18)
LIBBTBK_SRCS := $(TOP)/lib/libbtbk/btbk_lzss.c $(TOP)/lib/libbtbk/btbk_arc.c $(TOP)/lib/libbtbk/btbk_tad.c
BKP_DIR     := $(TOP)/application/backup
BKP_SRCS    := $(BKP_DIR)/bk_libc.c $(BKP_DIR)/bk_util.c $(BKP_DIR)/bk_media.c $(BKP_DIR)/bk_vol.c \
	       $(BKP_DIR)/bk_save.c $(BKP_DIR)/bk_rest.c $(BKP_DIR)/bk_main.c $(LIBBTBK_SRCS) $(LIBBPK_SRCS) \
	       $(TOP)/lib/libjson/json.c $(TOP)/lib/libxfu/xfu_name.c $(TOP)/lib/libxfu/xfu_util.c \
	       $(TOP)/lib/libtxc/txc.c $(TOP)/lib/libtxc/txc_tab.c $(TOP)/lib/libui/ui.c
BKP_ELF     := $(UOBJ)/backup.elf
BKP_REC     := $(UOBJ)/rec/01a0d8c4-52b0-7d15-9a3c-4e6f8b2d1c07_1.bin
BKP_CFLAGS  := $(MS_CFLAGS) -Wall -Wno-unused-parameter -Wno-stringop-truncation -Wno-format-truncation

$(BKP_ELF): $(APP_HDRS) $(MS_LIBTS) $(BKP_SRCS) $(BKP_DIR)/bk.h $(BKP_DIR)/bk_arg.h $(BKP_DIR)/bk_vol.h \
	    $(TOP)/include/ts/btbk.h $(TOP)/include/ts/bpk.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(BKP_CFLAGS) -o $@ $(MS_LIBTS) $(BKP_SRCS) -lc -lgcc

$(BKP_REC): $(BKP_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

# ファイル変換: 媒体・FTP のファイルと実身の相互変換の小物。newlib を使う。
# 変換の部品(lib/libxfu・lib/libtxc・lib/libftp)を結ぶ(設計書 17.17)。BTRON のファイルシステムの
# ディスク(BTRON の CD-ROM)は lib/libbtfs で読み、書庫管理の unp_obj.c で実身にする(設計書 11.9)
LIBBTFS_SRCS := $(TOP)/lib/libbtfs/btfs.c
XFC_DIR     := $(TOP)/application/xfconv
XFC_SRCS    := $(XFC_DIR)/xfc_libc.c $(XFC_DIR)/xfc_net.c $(XFC_DIR)/xfc_main.c $(XFC_DIR)/xfc_draw.c 	       $(XFC_DIR)/xfc_dlg.c $(XFC_DIR)/xfc_btron.c $(TOP)/lib/libui/ui.c \
	       $(TOP)/lib/libxfu/xfu_util.c $(TOP)/lib/libxfu/xfu_name.c $(TOP)/lib/libxfu/xfu_obj.c \
	       $(TOP)/lib/libxfu/xfu_imp.c $(TOP)/lib/libxfu/xfu_exp.c $(TOP)/lib/libxfu/xfu_fs.c \
	       $(TOP)/lib/libxfu/xfu_ftp.c $(TOP)/lib/libxfu/xfu_prc.c \
	       $(TOP)/lib/libtxc/txc.c $(TOP)/lib/libtxc/txc_tab.c $(TOP)/lib/libftp/ftp.c \
	       $(LIBBPK_SRCS) $(LIBBTFS_SRCS) $(ARC_DIR)/unp_obj.c $(TOP)/lib/libjson/json.c
XFC_ELF     := $(UOBJ)/xfconv.elf
# make SSH=1: SFTP in ファイル変換 and the command ssh, on libssh2 (tools/ssh/build.sh) and
# lib/libtls. libssh2 is fetched and built for this build's flags, outside the repository.
ifeq ($(SSH),1)
SSH_OUT     := $(UOBJ)/ssh
SSH_LIB     := $(SSH_OUT)/libssh2.a
SSH_INC     := -I$(HOME)/libssh2/libssh2-1.11.1/include -I$(TOP)/lib/libtls -I$(TOP)/lib/mbedtls/include \
	       '-DMBEDTLS_CONFIG_FILE="ts_tls_config.h"'
SFTP_SRCS   := $(TOP)/lib/libsftp/sftp.c $(TOP)/lib/libsftp/sftp_so.c $(TOP)/lib/libsftp/sftp_key.c
XFC_SSH_LIBS := $(SSH_LIB) $(TLS_LIB)
XFC_SRCS    += $(SFTP_SRCS)
$(SSH_LIB): $(TOP)/tools/ssh/build.sh $(TOP)/tools/ssh/libssh2_config.h $(TOP)/tools/ssh/ts_ssh_shim.h
	@mkdir -p $(dir $@)
	@ARCH=$(if $(filter x86_64,$(ARCH)),x86_64,aarch64) UFLAGS="$(ARCHFLAGS) $(UARCH_FP)" OUT=$(SSH_OUT) $(SHARED_X) bash $(TOP)/tools/ssh/build.sh all
else
XFC_SSH_LIBS :=
endif
XFC_REC     := $(UOBJ)/rec/01a0d8c4-52b1-7c21-9a31-4f5e6d7c8b91_1.bin
# 系の答える誤りの番号は下位の番号を持たない(sys/profile.h の TK_SUPPORT_SERCD)。
# プログラムの側でも E_OBJ などを同じ値にするため、どのファイルでも tk/errno.h が
# そう読むように言っておく(TRUE は tk/typedef.h と同じ値)
XFC_CFLAGS  := $(MS_CFLAGS) -Wall -Wno-unused-parameter -Wno-format-truncation -Wno-stringop-truncation 	       -DTK_SUPPORT_SERCD=0 -DTRUE=1 $(if $(filter 1,$(SSH)),-DUSE_SSH $(SSH_INC))

# whether SSH=1 is built in follows the flag, not the age of the file
XFC_SSH_STAMP := $(UOBJ)/xfc_ssh.stamp
$(shell mkdir -p $(UOBJ); [ -f $(XFC_SSH_STAMP) ] && [ "$$(cat $(XFC_SSH_STAMP))" = "$(SSH)" ] || echo "$(SSH)" > $(XFC_SSH_STAMP))

$(XFC_ELF): $(XFC_SSH_STAMP) $(XFC_SSH_LIBS) $(APP_HDRS) $(MS_LIBTS) $(XFC_SRCS) $(XFC_DIR)/xfc.h $(TOP)/lib/libxfu/xfu_in.h $(TOP)/include/ts/xfu.h 	    $(TOP)/include/ts/ui.h $(TOP)/include/ts/dtreq.h \
	    $(TOP)/include/ts/ftp.h $(TOP)/include/ts/txc.h $(TOP)/include/ts/btfs.h $(TOP)/include/ts/bpk.h \
	    $(ARC_DIR)/unp.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(XFC_CFLAGS) -o $@ $(MS_LIBTS) $(XFC_SRCS) $(XFC_SSH_LIBS) -lc -lgcc

$(XFC_REC): $(XFC_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

# 設定の小物: ネットワーク設定・システム環境設定・ユーザ環境設定。窓の部品は lib/libui、
# 設定の行は lib/libconf(カーネルと同じファイル)。newlib を使う。プログラム実身の
# レコード1(設計書 16.5.23)
UI_SRCS      := $(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libconf/conf.c $(TOP)/lib/libjson/json.c
ENV_CFLAGS   := $(MS_CFLAGS) -Wall -Wno-unused-parameter -Wno-format-truncation -Wno-stringop-truncation
ENV_HDRS     := $(APP_HDRS) $(MS_LIBTS) $(UI_SRCS) $(TOP)/include/ts/ui.h $(TOP)/include/ts/conf.h \
		$(USER_LD) $(TOP)/include/ts/svc.h
NETENV_ELF   := $(UOBJ)/netenv.elf
NETENV_REC   := $(UOBJ)/rec/01a0d8c4-52b5-7a41-8c61-2d7e9f0a1b31_1.bin

# make WG=1: 〈ＶＰＮ〉, with the sealing of its keys by Mbed TLS
ifeq ($(WG),1)
NETENV_WG_FLAGS := -DUSE_WG=1 '-DMBEDTLS_CONFIG_FILE="ts_tls_config.h"' -I$(TOP)/lib/libtls -I$(TOP)/lib/mbedtls/include
NETENV_WG_LIBS  := $(TOP)/lib/libposix/$(if $(UARCH_DIR),$(UARCH_DIR),)psx_stub.S $(TLS_LIB)
endif
NETENV_WG_STAMP := $(UOBJ)/netenv_wg.stamp
$(shell mkdir -p $(UOBJ); [ -f $(NETENV_WG_STAMP) ] && [ "$$(cat $(NETENV_WG_STAMP))" = "$(WG)" ] || echo "$(WG)" > $(NETENV_WG_STAMP))

$(NETENV_ELF): $(NETENV_WG_STAMP) $(NETENV_WG_LIBS) $(TOP)/application/netenv/ne_vpn.c $(ENV_HDRS) $(TOP)/application/netenv/netenv.c
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) $(NETENV_WG_FLAGS) -o $@ $(MS_LIBTS) $(UI_SRCS) $(TOP)/application/netenv/netenv.c $(NETENV_WG_LIBS) -lc -lgcc

$(NETENV_REC): $(NETENV_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

USERENV_ELF  := $(UOBJ)/userenv.elf
USERENV_REC  := $(UOBJ)/rec/01a0d8c4-52b7-7c63-8e83-4f9a012c3d53_1.bin

$(USERENV_ELF): $(ENV_HDRS) $(TOP)/application/userenv/userenv.c $(TOP)/include/ts/look.h \
		$(TOP)/lib/libtv/tv_vop.c $(TOP)/include/ts/tvvop.h $(TOP)/lib/libtv/tv_page.c $(TOP)/include/ts/tvpage.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(UI_SRCS) $(TOP)/application/userenv/userenv.c $(TOP)/lib/libtv/tv_vop.c $(TOP)/lib/libtv/tv_page.c -lc -lgcc

$(USERENV_REC): $(USERENV_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

SYSENV_ELF   := $(UOBJ)/sysenv.elf
SYSENV_REC   := $(UOBJ)/rec/01a0d8c4-52b6-7b52-9d72-3e8fa01b2c42_1.bin

SYSENV_DIR   := $(TOP)/application/sysenv
SYSENV_SRCS  := $(addprefix $(SYSENV_DIR)/, sysenv.c se_prog.c se_power.c se_screen.c se_look.c \
		se_dev.c se_cpu.c se_sound.c se_users.c se_font.c se_page.c) \
		$(TOP)/lib/libtv/tv_vop.c $(TOP)/lib/libtv/tv_page.c

$(SYSENV_ELF): $(ENV_HDRS) $(SYSENV_SRCS) $(SYSENV_DIR)/sysenv_int.h $(TOP)/application/dtask.h \
		$(TOP)/include/ts/look.h $(TOP)/include/ts/tvvop.h $(TOP)/include/ts/tvpage.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(UI_SRCS) $(SYSENV_SRCS) -lc -lgcc

$(SYSENV_REC): $(SYSENV_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

# 音量ミキサー: サウンドデバイスの全体とプログラムごとの音量(設計書 11.6)
SNDMIX_ELF   := $(UOBJ)/sndmix.elf
SNDMIX_REC   := $(UOBJ)/rec/01a0d8c4-5440-7a51-8c62-7e8f90a15440_1.bin

$(SNDMIX_ELF): $(ENV_HDRS) $(TOP)/application/sndmix/sndmix.c $(TOP)/include/ts/snd.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(UI_SRCS) $(TOP)/application/sndmix/sndmix.c -lc -lgcc

$(SNDMIX_REC): $(SNDMIX_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

ENV_RECS     := $(NETENV_REC) $(USERENV_REC) $(SYSENV_REC) $(SNDMIX_REC)

# 予定表: 月の表に日の予定の実身を並べるアプリ。上の帯の部品は lib/libui、年月の実身の
# 読み書きは application/calendar/cal_tad.c(カーネルの試験も結ぶ)。newlib を使う。
# プログラム実身のレコード1(設計書 11.10)
CAL_DIR      := $(TOP)/application/calendar
CAL_SRCS     := $(CAL_DIR)/cal_tad.c $(CAL_DIR)/cal_main.c $(TOP)/lib/libui/ui_libc.c \
		$(TOP)/lib/libui/ui.c $(TOP)/lib/libui/ui_prn.c $(TOP)/lib/libjson/json.c \
		$(TOP)/lib/libtad/tad_lnkvol.c $(TOP)/lib/libuuid/uuidtext.c \
		$(TOP)/lib/libtv/tv_vop.c $(TOP)/lib/libtv/tv_work.c $(TOP)/lib/libtv/tv_win.c $(TOP)/lib/libtv/tv_tray.c $(TOP)/lib/libtv/tv_rec.c
CAL_ELF      := $(UOBJ)/calendar.elf
CAL_REC      := $(UOBJ)/rec/01a0d8c4-52d4-7b31-9c42-5d6e7f809a12_1.bin

$(CAL_ELF): $(APP_HDRS) $(MS_LIBTS) $(CAL_SRCS) $(CAL_DIR)/cal_tad.h $(TOP)/include/ts/ui.h $(TOP)/include/ts/tadlnk.h \
	    $(TOP)/include/ts/sysdef.h $(TOP)/include/ts/dtreq.h $(TOP)/include/ts/tvvop.h $(TOP)/include/ts/tvwork.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(CAL_SRCS) -lc -lgcc

$(CAL_REC): $(CAL_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(CAL_REC)

# コード編集: 作業の場所の仮身のツリー、タブで開くファイル、端末の従属ウインドウを持つアプリ
# (application/codeedit)。端末は lterm(擬似端末の lt_pty.c も)、帯のタブは lib/libui。newlib を使う。
# 文字コードの変換は lib/libtxc、大きいファイルを読む作業のタスクと進み具合のパネルは lib/libtv/tv_work.c
# (newlib だけのプログラムなのでメモリの錠 rtp_mlock.c も結ぶ)。
# プログラム実身のレコード1で、メタデータとレコード0は etc/def にある(設計書 11.36)
CE_DIR      := $(TOP)/application/codeedit
CE_SRCS     := $(addprefix $(CE_DIR)/,ce_main.c ce_tree.c ce_text.c ce_edit.c ce_sync.c ce_term.c ce_find.c) $(LTERM_SRCS) $(LTERM_PTY_SRCS) 		$(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libui/ui_prn.c $(TOP)/lib/libjson/json.c 		$(TOP)/lib/libtxc/txc.c $(TOP)/lib/libtxc/txc_tab.c $(TOP)/lib/libtv/tv_work.c $(TOP)/lib/librtplay/rtp_mlock.c 		$(TOP)/lib/libuuid/uuidtext.c $(TOP)/lib/libposix/$(UARCH_DIR)psx_stub.S
CE_ELF      := $(UOBJ)/codeedit.elf
CE_REC      := $(UOBJ)/rec/01a0d8c4-5620-7a01-8b12-3c4d5e6f5620_1.bin

$(CE_ELF): $(APP_HDRS) $(MS_LIBTS) $(CE_SRCS) $(CE_DIR)/ce.h $(TOP)/application/lterm/lterm.h $(TOP)/include/ts/ui.h 	   $(TOP)/include/ts/txc.h $(TOP)/include/ts/tvwork.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(CE_SRCS) -lc -lgcc

$(CE_REC): $(CE_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(CE_REC)

# スライド: 文章の仮身が指す実身を1枚ずつ画面いっぱいに映すアプリ。文章と図形の組版と描画は
# カーネルと同じソースを TV_USER で結び(include/ts/tvport.h)、描画と書体はカーネルの
# SVC で行う。実時間制御TADは再生部 lib/librtplay を結んで自分の窓で再生する(実行系は lib/librtad、
# newlib だけのプログラムなのでメモリの錠 rtp_mlock.c も結ぶ)。
# パネルは lib/libui。newlib を使う。
# プログラム実身のレコード1(設計書 11.11)
SL_DIR       := $(TOP)/application/slide
TV_LIB_SRCS  := $(TOP)/lib/libtad/tad.c $(TOP)/lib/libtad/tad_link.c \
		$(TOP)/outer_kernel/tad/tad_edit.c $(TOP)/outer_kernel/tad/tad_pat.c \
		$(TOP)/outer_kernel/tad/tad_trig.c $(TOP)/outer_kernel/tad/tad_view.c $(TOP)/application/doc/docview.c \
		$(TOP)/application/fig/figview.c $(TOP)/application/fig/figgeom.c \
		$(TOP)/outer_kernel/om/om_vdraw.c $(TOP)/outer_kernel/dp/dp_pat.c \
		$(TOP)/outer_kernel/img/img_scale.c $(TOP)/lib/libuuid/uuidtext.c \
		$(TOP)/lib/libtv/tv_fn.c $(TOP)/lib/libtv/tv_src.c
SL_SRCS      := $(SL_DIR)/sl_deck.c $(SL_DIR)/sl_main.c $(TV_LIB_SRCS) $(TOP)/lib/libtv/tv_vop.c $(TOP)/lib/libtv/tv_work.c $(TOP)/lib/libtv/tv_win.c \
		$(TOP)/lib/librtad/rt_num.c $(TOP)/lib/librtad/rt_prog.c $(TOP)/lib/librtad/rt_run.c \
		$(TOP)/lib/librtplay/rtplay.c $(TOP)/lib/librtplay/rtp_mlock.c \
		$(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libui/ui_prn.c $(TOP)/lib/libjson/json.c
SL_ELF       := $(UOBJ)/slide.elf
SL_REC       := $(UOBJ)/rec/01a0d8c4-52d5-7c42-8d53-6e7f8091ab23_1.bin

$(SL_ELF): $(APP_HDRS) $(MS_LIBTS) $(SL_SRCS) $(TOP)/lib/libtad/tad_local.h $(TOP)/include/ts/tvwork.h \
	    $(TOP)/lib/librtad/rt_local.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(SL_SRCS) -lc -lgcc

$(SL_REC): $(SL_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(SL_REC)

# 基本図形編集: 図形の実身を普通のウインドウで編集するアプリ。表示はスライドと同じく
# カーネルと同じソースを TV_USER で結び、図形の編集の核は application/fig/figedit.c(デスクトップの
# 図形編集も結ぶ)、文字枠の編集は文章の編集の核 application/doc/docedit.c(デスクトップの基本文章編集も
# 結ぶ)。パネルは lib/libui。newlib を使う。プログラム実身のレコード1(設計書 11.3)
# 中身の実身(設計書 10.11.3): 読み書き、アドレッシング、R-tree は lib/libshc、TAD のツリーとの
# そろえは lib/libtv/tv_shc.c。図形と文章(lib/libtv/tv_app.c を結ぶもの)と表計算が結ぶ
SHC_SRCS     := $(TOP)/lib/libshc/shc_rt.c $(TOP)/lib/libshc/shc_wr.c $(TOP)/lib/libshc/shc_rd.c $(TOP)/lib/libshc/shc_req.c
SHC_HDRS     := $(TOP)/include/ts/shc.h $(TOP)/include/ts/tvshc.h
FG_DIR       := $(TOP)/application/fig
FG_SRCS      := $(FG_DIR)/fg_main.c $(FG_DIR)/fg_edit.c $(FG_DIR)/fg_link.c $(FG_DIR)/fg_text.c $(FG_DIR)/fg_tool.c $(FG_DIR)/figedit.c $(FG_DIR)/figtool.c $(FG_DIR)/figcanvas.c $(FG_DIR)/figpat.c $(FG_DIR)/fg_pat.c \
		$(TOP)/outer_kernel/img/png.c $(TOP)/outer_kernel/img/deflate.c $(TOP)/outer_kernel/img/inflate.c \
		$(TOP)/application/doc/docedit.c $(TOP)/application/doc/docfind.c $(TV_LIB_SRCS) $(TOP)/lib/libtv/tv_app.c $(TOP)/lib/libtv/tv_win.c $(TOP)/lib/libtv/tv_tray.c $(TOP)/lib/libtv/tv_work.c $(TOP)/lib/libtv/tv_list.c $(TOP)/lib/libtv/tv_vop.c $(SHC_SRCS) $(TOP)/lib/libtv/tv_shc.c $(TOP)/lib/libtv/tv_shcq.c 		$(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libui/ui_prn.c $(TOP)/lib/libjson/json.c
FG_ELF       := $(UOBJ)/figedit.elf
FG_REC       := $(UOBJ)/rec/01a0d6d1-08d2-7344-a6e2-6cede408d684_1.bin

$(FG_ELF): $(APP_HDRS) $(MS_LIBTS) $(FG_SRCS) $(SHC_HDRS) $(FG_DIR)/fg.h $(TOP)/include/ts/figedit.h $(TOP)/include/ts/figtool.h $(TOP)/include/ts/docedit.h $(TOP)/include/ts/tadlnk.h $(TOP)/include/ts/tvapp.h $(TOP)/include/ts/tvwork.h 	    $(TOP)/lib/libtad/tad_local.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(FG_SRCS) -lc -lgcc

$(FG_REC): $(FG_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(FG_REC)

# 基本文章編集: 文章の実身を普通のウインドウで編集するアプリ。編集の核は application/doc/docedit.c
# (デスクトップの基本文章編集も結ぶ)、メニューは docmenu.c、図形編集と共通の部分は lib/libtv/tv_app.c。
# 表示は TV_USER で結ぶ。パネルは lib/libui。newlib を使う。プログラム実身のレコード1(設計書 11.3)
DC_DIR       := $(TOP)/application/doc
DC_SRCS      := $(DC_DIR)/dc_main.c $(DC_DIR)/dc_host.c $(DC_DIR)/dc_link.c $(DC_DIR)/docedit.c $(DC_DIR)/docfind.c $(DC_DIR)/docmenu.c $(TOP)/application/fig/figedit.c \
		$(TOP)/outer_kernel/img/png.c $(TOP)/outer_kernel/img/deflate.c $(TOP)/outer_kernel/img/inflate.c \
		$(TV_LIB_SRCS) $(TOP)/lib/libtv/tv_app.c $(TOP)/lib/libtv/tv_win.c $(TOP)/lib/libtv/tv_tray.c $(TOP)/lib/libtv/tv_work.c $(TOP)/lib/libtv/tv_vop.c $(SHC_SRCS) $(TOP)/lib/libtv/tv_shc.c $(TOP)/lib/libtv/tv_shcq.c \
		$(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libui/ui_prn.c $(TOP)/lib/libjson/json.c
DC_ELF       := $(UOBJ)/docedit.elf
DC_REC       := $(UOBJ)/rec/01a0d6d1-08d1-781f-8f58-35c45aeacef9_1.bin

$(DC_ELF): $(APP_HDRS) $(MS_LIBTS) $(DC_SRCS) $(SHC_HDRS) $(DC_DIR)/dc.h $(TOP)/include/ts/docedit.h $(TOP)/include/ts/docmenu.h $(TOP)/include/ts/tadlnk.h $(TOP)/include/ts/tvapp.h $(TOP)/include/ts/tvwork.h \
	    $(TOP)/lib/libtad/tad_local.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(DC_SRCS) -lc -lgcc

$(DC_REC): $(DC_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(DC_REC)

# 文字種の変換: ほかのプログラムのウインドウのメニューの〈機能〉に機能を出す見本のプログラム。
# 中身の実身を読み(lib/libshc)、依頼のキューで変更を頼む。呼出しの受け取りと終わりは
# lib/libtv/tv_func.c、進み具合のパネルは lib/libtv/tv_work.c。newlib を使う。
# プログラム実身のレコード1(設計書 10.11.4、11.34.4)
FC_DIR       := $(TOP)/application/fnconv
FC_SRCS      := $(FC_DIR)/fc_main.c $(FC_DIR)/fc_conv.c $(TOP)/lib/libtv/tv_func.c $(TOP)/lib/libtv/tv_work.c $(SHC_SRCS) \
		$(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libui/ui_prn.c $(TOP)/lib/libjson/json.c \
		$(TOP)/lib/libuuid/uuidtext.c
FC_ELF       := $(UOBJ)/fnconv.elf
FC_REC       := $(UOBJ)/rec/01a0d8c4-5b60-7a51-8b62-9fab0c1d5b60_1.bin

$(FC_ELF): $(APP_HDRS) $(MS_LIBTS) $(FC_SRCS) $(SHC_HDRS) $(FC_DIR)/fc.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(FC_SRCS) -lc -lgcc

$(FC_REC): $(FC_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(FC_REC)

# 仮身一覧: 実身の仮身を並べたウインドウを普通のウインドウで扱うアプリ。基本図形編集のソースに
# application/cab/cb_main.c(仮身一覧であることを示す)を結んだもので、図形は編集せず仮身だけを扱い、
# メニューは仮身一覧のもの。表示は TV_USER で結ぶ。パネルは lib/libui。newlib を使う。
# プログラム実身のレコード1(設計書 11.3)
CB_DIR       := $(TOP)/application/cab
CB_SRCS      := $(CB_DIR)/cb_main.c $(FG_SRCS)
CB_ELF       := $(UOBJ)/vobjlist.elf
CB_REC       := $(UOBJ)/rec/01a0d6d1-08d3-72ef-ad1e-323b44cc2172_1.bin

$(CB_ELF): $(APP_HDRS) $(MS_LIBTS) $(CB_SRCS) $(FG_DIR)/fg.h $(TOP)/include/ts/figedit.h $(TOP)/include/ts/figtool.h $(TOP)/include/ts/docedit.h $(TOP)/include/ts/tadlnk.h $(TOP)/include/ts/tvapp.h \
	    $(TOP)/lib/libtad/tad_local.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(CB_SRCS) -lc -lgcc

$(CB_REC): $(CB_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(CB_REC)

# 原紙箱: 原紙を並べた実身を開くアプリ。仮身一覧と同じく基本図形編集のソースに
# application/basebox/bb_main.c(原紙箱であることを示す)を結んだもので、原紙は動かさず、運び出すと
# 新しい実身になる。表示は TV_USER で結ぶ。newlib を使う。プログラム実身のレコード1(設計書 11.2.2)
BB_DIR       := $(TOP)/application/basebox
BB_SRCS      := $(BB_DIR)/bb_main.c $(FG_SRCS)
BB_ELF       := $(UOBJ)/basebox.elf
BB_REC       := $(UOBJ)/rec/01a0d6d1-08d4-7809-bc38-c7d99aa28f29_1.bin

$(BB_ELF): $(APP_HDRS) $(MS_LIBTS) $(BB_SRCS) $(FG_DIR)/fg.h $(TOP)/include/ts/figedit.h $(TOP)/include/ts/figtool.h 	    $(TOP)/include/ts/docedit.h $(TOP)/include/ts/tadlnk.h $(TOP)/include/ts/tvapp.h 	    $(TOP)/include/ts/tadview.h $(TOP)/include/ts/dtreq.h 	    $(TOP)/lib/libtad/tad_local.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(BB_SRCS) -lc -lgcc

$(BB_REC): $(BB_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(BB_REC)

# 小物箱: プログラム箱の小物をデスクトップの順に並べるアプリ。仮身一覧と同じく基本図形編集のソースに
# application/accbox/ab_main.c(小物箱であることと一覧の作り方を示す)を結んだもので、一覧はデスクトップに
# 問い合わせてプロセスの中で作る。表示は TV_USER で結ぶ。newlib を使う。プログラム実身のレコード1(設計書 11.2.1)
AB_DIR       := $(TOP)/application/accbox
AB_SRCS      := $(AB_DIR)/ab_main.c $(FG_SRCS)
AB_ELF       := $(UOBJ)/accbox.elf
AB_REC       := $(UOBJ)/rec/01a0d6d1-08d5-7125-a6e5-6790429ce3a8_1.bin

$(AB_ELF): $(APP_HDRS) $(MS_LIBTS) $(AB_SRCS) $(FG_DIR)/fg.h $(TOP)/include/ts/figedit.h $(TOP)/include/ts/figtool.h 	    $(TOP)/include/ts/docedit.h $(TOP)/include/ts/tadlnk.h $(TOP)/include/ts/tvapp.h 	    $(TOP)/include/ts/tadview.h $(TOP)/include/ts/dtreq.h 	    $(TOP)/lib/libtad/tad_local.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(AB_SRCS) -lc -lgcc

$(AB_REC): $(AB_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(AB_REC)

# 原紙集め: すべてのアプリの原紙を原紙箱と同じ形の一覧で見せる小物。仮身一覧と同じく基本図形編集の
# ソースに application/basecol/bc_main.c(原紙集めであることと一覧の作り方を示す)を結んだもので、
# 一覧は図形としてプロセスの中で作る。表示は TV_USER で結ぶ。newlib を使う。
# プログラム実身のレコード1(設計書 11.2.3)
BC_DIR       := $(TOP)/application/basecol
BC_SRCS      := $(BC_DIR)/bc_main.c $(FG_SRCS)
BC_ELF      := $(UOBJ)/basecol.elf
BC_REC       := $(UOBJ)/rec/01a0d8c4-5b92-7c53-8d64-9fab0c1d5b92_1.bin

$(BC_ELF): $(APP_HDRS) $(MS_LIBTS) $(BC_SRCS) $(FG_DIR)/fg.h $(TOP)/include/ts/figedit.h $(TOP)/include/ts/figtool.h \
	    $(TOP)/include/ts/docedit.h $(TOP)/include/ts/tadlnk.h $(TOP)/include/ts/tvapp.h \
	    $(TOP)/include/ts/tadview.h $(TOP)/include/ts/dtreq.h \
	    $(TOP)/lib/libtad/tad_local.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(BC_SRCS) -lc -lgcc

$(BC_REC): $(BC_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(BC_REC)

# 基本印刷: 印刷設定・印刷詳細設定・画面表示のパネルを受け持つユーティリティ。デスクトップが印刷の
# 仕事ごとに起こし、ページを並べる・シートを描く・ファイルを書くことはデスクトップに頼む(DT_RQ_PRJOB)。
# 窓の部品は lib/libui。newlib を使う。プログラム実身のレコード1(設計書 11.22)
BP_DIR       := $(TOP)/application/bprint
BP_SRCS      := $(BP_DIR)/bp_main.c $(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c
BP_ELF       := $(UOBJ)/bprint.elf
BP_REC       := $(UOBJ)/rec/01a0d8c4-53a0-7b11-8c22-4d5e6f7a8b90_1.bin

$(BP_ELF): $(APP_HDRS) $(MS_LIBTS) $(BP_SRCS) $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(BP_SRCS) -lc -lgcc

$(BP_REC): $(BP_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(BP_REC)

# 画面印刷: 画面印刷／画面保存と保存先のパネルを受け持つ小物。画面を読むこと、範囲のドラッグ、
# PrintScreen の待ち、取り込んだものの保存・トレー・印刷はデスクトップに頼む(DT_RQ_SCRPRINT)。
# 窓の部品は lib/libui。newlib を使う。プログラム実身のレコード1(設計書 11.24)
SP_DIR       := $(TOP)/application/scrprint
SP_SRCS      := $(SP_DIR)/sp_main.c $(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c
SP_ELF       := $(UOBJ)/scrprint.elf
SP_REC       := $(UOBJ)/rec/01a0d8c4-53d0-7a21-8b32-4c5d6e7f53d0_1.bin

$(SP_ELF): $(APP_HDRS) $(MS_LIBTS) $(SP_SRCS) $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(SP_SRCS) -lc -lgcc

$(SP_REC): $(SP_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(SP_REC)

# システムの道具: 屑実身操作、実身/仮身検索、仮身ネットワーク、ウインドウ一覧。それぞれ別のアプリで、
# 仮身一覧と同じく基本図形編集のソースに、道具どうしで共通の application/systool/st_list.c と、
# 道具ごとの一覧の作り方(tr_main.c、sr_main.c、nw_main.c、wl_main.c)を結んだもの。一覧は図形として
# プロセスの中で作り、デスクトップにしかできないことは頼む。表示は TV_USER で結ぶ。newlib を使う。
# プログラム実身のレコード1(設計書 11.2.4)
ST_DIR       := $(TOP)/application/systool
ST_SRCS      := $(ST_DIR)/st_list.c $(FG_SRCS)
ST_DEPS      := $(APP_HDRS) $(MS_LIBTS) $(ST_SRCS) $(ST_DIR)/st.h $(FG_DIR)/fg.h $(TOP)/include/ts/figedit.h \
		$(TOP)/include/ts/figtool.h $(TOP)/include/ts/docedit.h $(TOP)/include/ts/tadlnk.h \
		$(TOP)/include/ts/tvapp.h $(TOP)/include/ts/tadview.h $(TOP)/include/ts/dtreq.h \
		$(TOP)/lib/libtad/tad_local.h $(USER_LD) $(TOP)/include/ts/svc.h
TR_ELF       := $(UOBJ)/trashobj.elf
TR_REC       := $(UOBJ)/rec/01a0d6d1-08d6-7896-adb0-7469517f6b4b_1.bin
SR_ELF       := $(UOBJ)/objsearch.elf
SR_REC       := $(UOBJ)/rec/01a0d6d1-08d7-75a5-aac9-341907329044_1.bin
NW_ELF       := $(UOBJ)/vnetwork.elf
NW_REC       := $(UOBJ)/rec/01a0d6d1-08d8-7fad-953e-8efd87b6fdb2_1.bin
WL_ELF       := $(UOBJ)/winlist.elf
WL_REC       := $(UOBJ)/rec/01a0d8c4-52e2-7c63-9d74-e8f9a0b1c2d3_1.bin

$(TR_ELF): $(ST_DEPS) $(ST_DIR)/tr_main.c
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(ST_DIR)/tr_main.c $(ST_SRCS) -lc -lgcc

$(SR_ELF): $(ST_DEPS) $(ST_DIR)/sr_main.c
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(ST_DIR)/sr_main.c $(ST_SRCS) -lc -lgcc

$(NW_ELF): $(ST_DEPS) $(ST_DIR)/nw_main.c
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(ST_DIR)/nw_main.c $(ST_SRCS) -lc -lgcc

$(WL_ELF): $(ST_DEPS) $(ST_DIR)/wl_main.c
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(ST_DIR)/wl_main.c $(ST_SRCS) -lc -lgcc

$(TR_REC): $(TR_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

$(SR_REC): $(SR_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

$(NW_REC): $(NW_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

$(WL_REC): $(WL_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(TR_REC) $(SR_REC) $(NW_REC) $(WL_REC)

# トレー: トレーの全部の段を見せる小物。パネルはデータボックスの定義(縦に並ぶ段のタグ)を lib/libui で開き、
# 紙の上の段の中身はプロセスが描く。文章と図形の組版と描画はカーネルと同じソースを TV_USER で結ぶ。
# newlib を使う。プログラム実身のレコード1(設計書 11.27)
TRV_DIR      := $(TOP)/application/trayview
TRV_SRCS     := $(TRV_DIR)/trv_main.c $(TV_LIB_SRCS) 		$(TOP)/outer_kernel/img/png.c $(TOP)/outer_kernel/img/deflate.c $(TOP)/outer_kernel/img/inflate.c 		$(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libjson/json.c
TRV_ELF      := $(UOBJ)/trayview.elf
TRV_REC      := $(UOBJ)/rec/01a0d8c4-5430-7a31-8b42-5c6d7e8f5430_1.bin

$(TRV_ELF): $(APP_HDRS) $(MS_LIBTS) $(TRV_SRCS) $(TOP)/include/ts/ui.h $(TOP)/include/ts/tray.h 	    $(TOP)/include/ts/tadview.h $(TOP)/lib/libtad/tad_local.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(TRV_SRCS) -lc -lgcc

$(TRV_REC): $(TRV_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(TRV_REC)

# 管理情報: 実身の管理情報を見せて設定するプログラム。デスクトップが仮身の〈管理情報〉から実身ごとに
# プロセスを起こす。パネルはデータボックスの定義を lib/libui で開き、保護は自分で ob_set_prt する。
# 機能付箋と起動固定はデスクトップに頼む。newlib を使う。プログラム実身のレコード1(設計書 18.15)
RI_DIR       := $(TOP)/application/realinfo
RI_SRCS      := $(RI_DIR)/ri_main.c $(TOP)/lib/libtad/tad.c $(TOP)/lib/libtad/tad_link.c 		$(TOP)/lib/libuuid/uuidtext.c $(TOP)/lib/libtv/tv_fn.c $(TOP)/lib/libtv/tv_tray.c 		$(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libjson/json.c
RI_ELF       := $(UOBJ)/realinfo.elf
RI_REC       := $(UOBJ)/rec/01a0d8c4-5432-7c53-8d64-7e8f90a15432_1.bin

$(RI_ELF): $(APP_HDRS) $(MS_LIBTS) $(RI_SRCS) $(TOP)/include/ts/ui.h $(TOP)/include/ts/dtreq.h 	    $(TOP)/lib/libtad/tad_local.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(RI_SRCS) -lc -lgcc

$(RI_REC): $(RI_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(RI_REC)

# ディスク操作: デスクトップのメニュー「ディスク操作」の項目(接続、切り離し、状態表示、区画作成、拡張)を
# 行うプログラム。ディスク修復: TSFS のボリュームを検査し修復する小物。どちらもパネルはデータボックスの定義を
# lib/libui で開き、ディスクとボリュームのことはデスクトップに頼み(DT_RQ_DISK)、検査はカーネルの
# ob_chk_vol で行う。newlib を使う。プログラム実身のレコード1(設計書 11.25、11.26)
DOP_SRCS     := $(TOP)/application/diskop/dop_main.c $(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c \
		$(TOP)/lib/libjson/json.c
DOP_ELF      := $(UOBJ)/diskop.elf
DOP_REC      := $(UOBJ)/rec/01a0d8c4-53e8-7d61-8e71-4b5c6d7e53e8_1.bin
DF_SRCS      := $(TOP)/application/diskfix/df_main.c $(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c \
		$(TOP)/lib/libui/ui_prn.c $(TOP)/lib/libjson/json.c $(TOP)/lib/libuuid/uuidtext.c
DF_ELF       := $(UOBJ)/diskfix.elf
DF_REC       := $(UOBJ)/rec/01a0d8c4-53e0-7a31-8c42-5d6e7f8053e0_1.bin
DISK_DEPS    := $(APP_HDRS) $(MS_LIBTS) $(TOP)/include/ts/ui.h $(TOP)/include/ts/dtreq.h \
		$(TOP)/include/ts/tsfsck.h $(TOP)/include/ts/uiprn.h $(USER_LD) $(TOP)/include/ts/svc.h

$(DOP_ELF): $(DISK_DEPS) $(DOP_SRCS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(DOP_SRCS) -lc -lgcc

$(DF_ELF): $(DISK_DEPS) $(DF_SRCS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(DF_SRCS) -lc -lgcc

$(DOP_REC): $(DOP_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

$(DF_REC): $(DF_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(DOP_REC) $(DF_REC)

# システム登録: PC の内蔵のディスクにシステムを写す小物(x64 のほかでは使えないと言って終わる)。
# パネルはデータボックスの定義を lib/libui で開き、ディスクを調べて写すのはカーネル
# (application/sysinst/si_core.c)で、デスクトップに頼む(DT_RQ_SYSINST)。newlib を使う。
# プログラム実身のレコード1(設計書 11.32)
SI_SRCS      := $(TOP)/application/sysinst/si_main.c $(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c \
		$(TOP)/lib/libjson/json.c
SI_ELF       := $(UOBJ)/sysinst.elf
SI_REC       := $(UOBJ)/rec/01a0d8c4-54c0-7a11-8c22-4d5e6f7054c0_1.bin

$(SI_ELF): $(DISK_DEPS) $(SI_SRCS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(SI_SRCS) -lc -lgcc

$(SI_REC): $(SI_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(SI_REC)

# イメージ書込み: イメージ(sd.img を取り込んだ実身)を、挿した USB のディスクや SD カードの全体に書き込み、
# 読み返して照合する小物。パネルはデータボックスの定義を lib/libui で開き、媒体を調べて書き込むのは
# カーネル(application/mediawr/mediawr.c)で、デスクトップに頼む(DT_RQ_MEDIAWR)。newlib を使う。
# プログラム実身のレコード1(設計書 11.39)
MW_SRCS      := $(TOP)/application/mediawr/mw_main.c $(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c \
		$(TOP)/lib/libjson/json.c
MW_ELF       := $(UOBJ)/mediawr.elf
MW_REC       := $(UOBJ)/rec/01a0d8c4-5d10-7a11-8b22-3c4d5e6f5d10_1.bin

$(MW_ELF): $(DISK_DEPS) $(MW_SRCS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(MW_SRCS) -lc -lgcc

$(MW_REC): $(MW_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(MW_REC)

# かな入力練習: 問題文を打ち、次に打つキーをキーボードの図に示すアプリ。キーボードとかなの
# 配列の表は lib/libkbmap、判定と成績は application/kanatype/kp_eng.c(どちらもカーネルの試験も
# 結ぶ)。結果のパネルは lib/libui。newlib を使う。プログラム実身のレコード1(設計書 11.14)
KANA_DIR     := $(TOP)/application/kanatype
KBMAP_SRCS   := $(TOP)/lib/libkbmap/kbmap.c $(TOP)/lib/libkbmap/kbmap_tab.c
KANA_SRCS    := $(KANA_DIR)/kp_eng.c $(KANA_DIR)/kp_main.c $(KBMAP_SRCS) $(TOP)/lib/libui/ui_libc.c \
		$(TOP)/lib/libui/ui.c $(TOP)/lib/libjson/json.c $(TOP)/lib/libtv/tv_win.c
KANA_ELF     := $(UOBJ)/kanatype.elf
KANA_REC     := $(UOBJ)/rec/01a0d8c4-52f0-7a01-8b12-3c4d5e6f7a90_1.bin

$(KANA_ELF): $(APP_HDRS) $(MS_LIBTS) $(KANA_SRCS) $(KANA_DIR)/kp_eng.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(KANA_SRCS) -lc -lgcc

$(KANA_REC): $(KANA_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(KANA_REC)

# BeFC、BeSFC: ゲーム機のエミュレータ。ウインドウは application/befc/emu_main.c を2度翻訳する
# (後者は EMU_SFC)。コアはこのOSのヘッダを見ない。newlib を使う(設計書 11.32)
BEFC_DIR     := $(TOP)/application/befc
BEFC_SRCS    := $(BEFC_DIR)/emu_main.c $(BEFC_DIR)/cpu.c $(BEFC_DIR)/ppu.c $(BEFC_DIR)/apu.c $(BEFC_DIR)/cart.c \
		$(BEFC_DIR)/nes.c $(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libjson/json.c
BEFC_ELF     := $(UOBJ)/befc.elf
BEFC_REC     := $(UOBJ)/rec/01a0d8c4-5500-7a01-8b12-3c4d5e6f7b50_1.bin

$(BEFC_ELF): $(APP_HDRS) $(MS_LIBTS) $(BEFC_SRCS) $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -O2 -Wno-unused-variable -Wno-unused-function -I$(BEFC_DIR) -o $@ $(MS_LIBTS) $(BEFC_SRCS) -lc -lgcc

$(BEFC_REC): $(BEFC_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(BEFC_REC)

# BeSFCのコアは非商用のライセンスのコードを含むので、このリポジトリに置かない。make besfcpkg の
# ときだけ BESFC_EXT のリポジトリのソースを結ぶ。ウインドウは emu_main.c を EMU_SFC で翻訳する(設計書 11.32)
BESFC_EXT    ?= $(abspath $(TOP)/../besfc)
BESFC_CORE   := cpu65816 sa1cpu sa1 ppu spc700 dsp dsp1 dsp2 dsp3 dsp4 superfx cx4 sdd1 srtc st010 obc1 cart snes
BESFC_SRCS   := $(BEFC_DIR)/emu_main.c $(addprefix $(BESFC_EXT)/,$(addsuffix .c,$(BESFC_CORE))) \
		$(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libjson/json.c
BESFC_ELF    := $(UOBJ)/besfc.elf
BESFC_REC    := $(UOBJ)/besfcrec/01a0d8c4-5501-7a01-8b12-3c4d5e6f7b60_1.bin

$(BESFC_ELF): $(APP_HDRS) $(MS_LIBTS) $(BESFC_SRCS) $(BEFC_DIR)/emu_pad.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -O2 -fno-strict-aliasing -Wno-unused-variable -Wno-unused-function -DEMU_SFC -I$(BEFC_DIR) -I$(BESFC_EXT) -o $@ $(MS_LIBTS) $(BESFC_SRCS) -lc -lgcc

$(BESFC_REC): $(BESFC_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

# BeFCはイメージに入るが、更新用に単独でも配布できる。make befcpkg で $(UOUT)/pkg/befc.tpk を作る
befcpkg: $(BEFC_REC)
	@mkdir -p $(UOUT)/pkg
	@python3 $(TOP)/tools/mktpk.py --from $(TOP)/etc/def --from $(UOBJ)/rec --program befc -o $(UOUT)/pkg/befc.tpk

# BeSFCはイメージとシステムの.tpkに入れない。make besfcpkg で $(UOUT)/pkg/besfc.tpk を作る(設計書 11.32)
ifeq ($(wildcard $(BESFC_EXT)/superfx.c),)
besfcpkg:
	@echo 'besfcpkg: BeSFCのソースがありません: $(BESFC_EXT)。BESFC_EXT=<BeSFCのリポジトリ> で指定してください'
	@exit 1
else
besfcpkg: $(BESFC_REC)
	@mkdir -p $(UOUT)/pkg
	@python3 $(TOP)/tools/mktpk.py --from $(TOP)/etc/pkgdef/besfc --from $(UOBJ)/besfcrec --program besfc -o $(UOUT)/pkg/besfc.tpk
	@mkdir -p $(UOUT)/pkg/besfc-LICENSES
	@cp $(BESFC_EXT)/LICENSES/* $(UOUT)/pkg/besfc-LICENSES/
endif

# 単語登録: かな漢字変換のユーザ辞書に単語を登録する小物。辞書の行の読み書きは lib/libudic
# (カーネルの変換器と試験も結ぶ)、窓の部品は lib/libui。newlib を使う。プログラム実身の
# レコード1(設計書 11.16)
WD_DIR       := $(TOP)/application/worddic
WD_SRCS      := $(WD_DIR)/wd_main.c $(TOP)/lib/libudic/udic.c $(TOP)/lib/libui/ui_libc.c \
		$(TOP)/lib/libui/ui.c $(TOP)/lib/libjson/json.c
WD_ELF       := $(UOBJ)/worddic.elf
WD_REC       := $(UOBJ)/rec/01a0d8c4-5312-7c23-8d34-5e6f7b8c9d12_1.bin

$(WD_ELF): $(APP_HDRS) $(MS_LIBTS) $(WD_SRCS) $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(WD_SRCS) -lc -lgcc

$(WD_REC): $(WD_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(WD_REC)

# キー配列: キーボードの配列を絵で示し、絵のキーで入力する画面キーボードの小物。窓は入力の対象を
# 取らない(WM_ATTR_NOFOCUS)。配列と付け替えは km_get・km_set、キーの入力は wm_key_put。newlib を
# 使う。プログラム実身のレコード1(設計書 11.15)
KM_DIR       := $(TOP)/application/keymap
KM_SRCS      := $(KM_DIR)/km_main.c $(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c $(TOP)/lib/libjson/json.c
KM_ELF       := $(UOBJ)/keymap.elf
KM_REC       := $(UOBJ)/rec/01a0d8c4-52e8-7b19-9c2a-3d4e5f6a7b84_1.bin

$(KM_ELF): $(APP_HDRS) $(MS_LIBTS) $(KM_SRCS) $(TOP)/include/ts/keymap.h $(TOP)/include/ts/wm.h \
	   $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(KM_SRCS) -lc -lgcc

$(KM_REC): $(KM_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(KM_REC)

# ソフトウェアキーボード: ポインタやタッチパネルで押す画面のキーボードの小物。窓は入力の対象を取らず
# (WM_ATTR_NOFOCUS)、ほかの窓より前に浮かび(WM_ATTR_FLOAT)、大きさを変えられ、キーは窓の大きさに
# 合わせて伸び縮みする。配列は英字(QWERTY)、TRON 配列(sk_tron.c)、μTRON 配列(sk_utron.c、左右の窓)。キーの形は縁をなめらかにして描く(sk_draw.c)。キーの入力は wm_key_put、選んだ
# 配列はユーザ情報の実身の行(lib/libconf)。newlib を使う。プログラム実身のレコード1(設計書 11.31)
SK_DIR       := $(TOP)/application/softkb
SK_SRCS      := $(SK_DIR)/sk_main.c $(SK_DIR)/sk_tron.c $(SK_DIR)/sk_utron.c $(SK_DIR)/sk_draw.c $(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c \
		$(TOP)/lib/libconf/conf.c $(TOP)/lib/libjson/json.c
SK_ELF       := $(UOBJ)/softkb.elf
SK_REC       := $(UOBJ)/rec/01a0d8c4-54b0-7ac1-8cd2-9fab0c1d54b0_1.bin

$(SK_ELF): $(APP_HDRS) $(MS_LIBTS) $(SK_SRCS) $(SK_DIR)/sk.h $(TOP)/include/ts/keymap.h $(TOP)/include/ts/wm.h \
	   $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(SK_SRCS) -lc -lgcc

$(SK_REC): $(SK_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(SK_REC)

# 電卓: 四則、メモリ、関数電卓の小物。数は十進(cu_dec.c。カーネルの試験も結ぶ)で持ち、関数だけを
# 倍精度(cu_fn.c、libm)で求める。窓の部品は lib/libui。newlib を使う。プログラム実身のレコード1(設計書 11.17)
CU_DIR       := $(TOP)/application/calculator
CU_SRCS      := $(CU_DIR)/cu_main.c $(CU_DIR)/cu_eng.c $(CU_DIR)/cu_dec.c $(CU_DIR)/cu_fn.c \
		$(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c
CU_ELF       := $(UOBJ)/calculator.elf
CU_REC       := $(UOBJ)/rec/01a0d8c4-5320-7a41-8b52-6c7d8e9fa020_1.bin

$(CU_ELF): $(APP_HDRS) $(MS_LIBTS) $(CU_SRCS) $(CU_DIR)/cu_dec.h $(CU_DIR)/cu_eng.h $(CU_DIR)/cu_cases.h \
	   $(TOP)/include/ts/ui.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(CU_SRCS) -lm -lc -lgcc

$(CU_REC): $(CU_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(CU_REC)

# マイクロカード: カード型データベース。カードと記録(マイクロカード実身のレコードタイプ31)、検索、
# 並べ替え、書き出しと読み込み、差し込みは application/mcard の mc_db.c ほか(カーネルの試験も結ぶ)、
# 表計算の記録は application/calc/calc_tad.c、TRON コードは lib/libbpk、ファイルの文字コードは
# lib/libtxc、窓の部品は lib/libui。newlib を使う。プログラム実身のレコード1(設計書 11.18)
MC_DIR       := $(TOP)/application/mcard
MC_ENG       := $(addprefix $(MC_DIR)/,mc_db.c mc_bin.c mc_rx.c mc_var.c mc_io.c mc_merge.c mc_prn.c)
MC_SRCS      := $(addprefix $(MC_DIR)/,mc_main.c mc_card.c mc_list.c mc_edit.c mc_dlg.c mc_obj.c mc_libc.c) \
		$(MC_ENG) $(TOP)/application/calc/calc_tad.c $(TOP)/application/calendar/cal_tad.c \
		$(LIBBPK_DIR)/bpk_tron.c $(LIBBPK_DIR)/bpk_jis.c $(TOP)/lib/libtxc/txc.c $(TOP)/lib/libtxc/txc_tab.c \
		$(TOP)/lib/libui/ui.c $(TOP)/lib/libui/ui_prn.c $(TOP)/lib/libjson/json.c $(TOP)/lib/libtv/tv_vop.c \
		$(TOP)/lib/libtv/tv_work.c $(TOP)/lib/libtv/tv_win.c $(TOP)/lib/libtv/tv_tray.c
MC_ELF       := $(UOBJ)/mcard.elf
MC_REC       := $(UOBJ)/rec/01a0d8c4-5330-7a51-8c62-7d8e9fab3030_1.bin

$(MC_ELF): $(APP_HDRS) $(MS_LIBTS) $(MC_SRCS) $(MC_DIR)/mc.h $(MC_DIR)/mc_db.h $(TOP)/application/calc/calc_tad.h \
	   $(TOP)/application/calendar/cal_tad.h $(TOP)/include/ts/tvvop.h $(TOP)/include/ts/tvwork.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(MC_SRCS) -lc -lgcc

$(MC_REC): $(MC_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(MC_REC)

# 電子手帳: 予定表、カレンダー、住所録を1つの文章の実身に持つアプリ。実身の読み書き、休日、検索、
# 印刷の頁は application/techo/tc_db.c(カーネルの試験も結ぶ)、文章を書く部品は
# application/calendar/cal_tad.c、窓の部品は lib/libui。newlib を使う。プログラム実身のレコード1(設計書 11.23)
TC_DIR       := $(TOP)/application/techo
TC_SRCS      := $(addprefix $(TC_DIR)/,tc_main.c tc_draw.c tc_edit.c tc_db.c) \
		$(TOP)/application/calendar/cal_tad.c $(TOP)/lib/libui/ui_libc.c $(TOP)/lib/libui/ui.c \
		$(TOP)/lib/libui/ui_prn.c $(TOP)/lib/libjson/json.c $(TOP)/lib/libtv/tv_work.c $(TOP)/lib/libtv/tv_win.c $(TOP)/lib/libtv/tv_tray.c
TC_ELF       := $(UOBJ)/techo.elf
TC_REC       := $(UOBJ)/rec/01a0d8c4-53c0-7a11-8b22-3c4d5e6f53c0_1.bin

$(TC_ELF): $(APP_HDRS) $(MS_LIBTS) $(TC_SRCS) $(TC_DIR)/tc.h $(TC_DIR)/tc_db.h \
	   $(TOP)/application/calendar/cal_tad.h $(TOP)/include/ts/tvwork.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -o $@ $(MS_LIBTS) $(TC_SRCS) -lc -lgcc

$(TC_REC): $(TC_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(TC_REC)

# 文字検索: 文字をコード一覧、漢字のよみ・画数・部品、記号の名称・部品から探して入力する小物。辞書と検索と
# 文字集合は application/charsearch の cs_dic.c と cs_code.c(カーネルの試験も結ぶ)、TRON コードは lib/libbpk、
# 窓の部品は lib/libui。newlib を使う。プログラム実身のレコード1(設計書 11.19)
CS_DIR       := $(TOP)/application/charsearch
CS_SRCS      := $(CS_DIR)/cs_main.c $(CS_DIR)/cs_dic.c $(CS_DIR)/cs_code.c $(CS_DIR)/cs_libc.c \
		$(LIBBPK_DIR)/bpk_tron.c $(LIBBPK_DIR)/bpk_jis.c $(TOP)/lib/libui/ui.c
CS_ELF       := $(UOBJ)/charsearch.elf
CS_REC       := $(UOBJ)/rec/01a0d8c4-5350-7a61-8d72-9fab0c1d5050_1.bin

$(CS_ELF): $(APP_HDRS) $(MS_LIBTS) $(CS_SRCS) $(CS_DIR)/cs_dic.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -I$(CS_DIR) -o $@ $(MS_LIBTS) $(CS_SRCS) -lc -lgcc

$(CS_REC): $(CS_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(CS_REC)

# 文字検索の辞書実身のレコード1。tools/gen_chardic.py が CHARDIC_SRC に取得した公開データ(Unihan、
# KANJIDIC2、KRADFILE、KanjiVG。取得は tools/gen_chardic.py fetch ~/chardic)と Python の文字表から作る。
# データがなければ、よみと部品のない辞書になる。メタデータとレコード0は etc/def にある(設計書 11.19)
CHARDIC_SRC  ?= $(HOME)/chardic
CHARDIC_REC  := $(UOBJ)/rec/01a0d8c4-5354-7d94-8a05-cd2e3f405454_1.bin

$(CHARDIC_REC): $(TOP)/tools/gen_chardic.py $(wildcard $(CHARDIC_SRC)/*.zip $(CHARDIC_SRC)/*.gz) \
		$(wildcard $(TOP)/etc/font/NotoSansJP-Regular.otf)
	@mkdir -p $(dir $@)
	@echo 'GEN $@'
	@python3 $(TOP)/tools/gen_chardic.py make $(CHARDIC_SRC) $@.tmp --font $(TOP)/etc/font/NotoSansJP-Regular.otf
	@mv $@.tmp $@

EXTRA_RECS += $(CHARDIC_REC)

# 実時間メディア: 実時間制御TADの音(音声ファイル、音符、MIDI、PCM)を鳴らすプロセス。デスクトップの
# 再生部(lib/librtplay、再生するアプリに結ぶ)が子のプロセスとして起動する。newlib と libm、MP3 は minimp3。プログラム実身の
# レコード1(設計書 15.6)
RTM_DIR      := $(TOP)/application/rtmedia
RTM_SRCS     := $(RTM_DIR)/rtm_main.c $(RTM_DIR)/rtm_mix.c $(RTM_DIR)/rtm_synth.c $(RTM_DIR)/rtm_dec.c \
		$(RTM_DIR)/rtm_libc.c
RTM_ELF      := $(UOBJ)/rtmedia.elf
RTM_REC      := $(UOBJ)/rec/01a0d8c4-52da-7c34-9d45-be6f708192a3_1.bin
RTM_CFLAGS   := $(ARCHFLAGS) $(UARCH_FP) -fno-stack-protector -O2 -g -nostdlib -nostartfiles -static \
		-I$(TOP)/include -I$(TOP)/config -T $(USER_LD) -Wl,--build-id=none -Wall -Wno-unused-parameter

$(RTM_ELF): $(APP_HDRS) $(MS_LIBTS) $(RTM_SRCS) $(RTM_DIR)/rtm.h $(RTM_DIR)/minimp3.h $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(RTM_CFLAGS) -o $@ $(MS_LIBTS) $(RTM_SRCS) -lm -lc -lgcc

$(RTM_REC): $(RTM_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

EXTRA_RECS += $(RTM_REC)

# C++ の実行時とスレッド、それで作るプログラム(設計書 17.19)
include cxxrt.mk
# POSIX のプログラム(コマンドとシェル)の土台 lib/libposix(設計書 5.8)
include posix.mk
# ブラウザ(Chromium の移植)は別のリポジトリ tessron-chromium にあり、make BROWSER=1 の
# ときだけそこの browser.mk を読んで、イメージに取り込む。置き場は CHROMIUM で変えられる
CHROMIUM ?= $(abspath $(TOP)/../tessron-chromium)
# Raspberry Pi のカードの像のシステムのボリュームは 2GB にする。使う人の実身の置き場でもあり、
# 中身ぎりぎりの大きさでは原紙からの実身も作れなくなる。browser.mk の大きさより先に決める
ifneq ($(filter _RPI5_ _RPI4_,$(TARGET)),)
SYS_VOL_SIZE ?= 2G
endif
ifeq ($(BROWSER),1)
ifeq ($(wildcard $(CHROMIUM)/build_make/browser.mk),)
$(error BROWSER=1: no $(CHROMIUM)/build_make/browser.mk (CHROMIUM=<tessron-chromium>))
endif
include $(CHROMIUM)/build_make/browser.mk
endif

# コマンドの v8prog(実身 bin に仮身がある、設計書 16.5.19): browser.mk が作る $(BROWSER_OUT)/v8prog.elf を strip してレコード1にする。
# ($(BROWSER_OUT) は $(UOBJ))
# システムのボリュームだけに載せる(strip 後で約47MB)。CMD_V8=0 で外す。外すと実身は実行形式なしで残る
CMD_V8 ?= $(BROWSER)
ifeq ($(CMD_V8)$(filter v8prog,$(BROWSER_PROGS)),1v8prog)
CMD_V8_REC := $(UOBJ)/rec/01a0d8c4-5464-7eb5-80c6-de3f405f5464_1.bin

$(CMD_V8_REC): $(BROWSER_OUT)/v8prog.elf
	@mkdir -p $(dir $@)
	@$(CROSS)strip -o $@ $<
else
CMD_V8_REC :=
$(shell rm -f $(UOBJ)/rec/01a0d8c4-5464-7eb5-80c6-de3f405f5464_1.bin)
endif

# 基本表計算: 表計算の実身を編集するアプリ。画面と xmlTAD の読み書きは C(application/calc、
# 読み書きの calc_tad.c はカーネルの試験も結ぶ)、数式は V8 で formula.min.js と移植した
# calc_engine.js を動かす(calc_v8.cc)。V8 は tessron-chromium の build.sh v8app が結ぶ。
# CALC_V8=0 なら V8 を結ばず、四則と基本の関数だけの小さな評価器(calc_ceval.c)で動く。
# 既定は BROWSER と同じ。プログラム実身のレコード1(設計書 11.13)
CALC_V8      ?= $(BROWSER)
CALC_DIR     := $(TOP)/application/calc
CALC_COBJ    := $(patsubst %,$(UOBJ)/calc/%.o,calc_main calc_draw calc_edit calc_panel calc_obj calc_chart calc_test \
		calc_print calc_tad cal_tad ui ui_prn json tad_lnkvol uuidtext tv_vop tv_work tv_win tv_tray tv_rec shc_rt shc_wr shc_rd shc_req)
CALC_HDRS    := $(CALC_DIR)/calc.h $(CALC_DIR)/calc_tad.h $(CALC_DIR)/calc_eng.h $(CALC_DIR)/calc_cases.h \
		$(TOP)/application/calendar/cal_tad.h $(TOP)/include/ts/tadlnk.h $(TOP)/include/ts/tvvop.h $(TOP)/include/ts/tvwork.h $(TOP)/include/ts/shc.h $(APP_HDRS)
CALC_CFLAGS  := $(TSPOSIX_CFLAGS) -Wall -Wno-unused-parameter -Wno-format-truncation -Wno-stringop-truncation
CALC_REC     := $(UOBJ)/rec/01a0d8c4-52e5-7e86-8f97-0a1b2c3d4e51_1.bin
CALC_STAMP   := $(UOBJ)/calc.stamp
$(shell mkdir -p $(UOBJ); [ -f $(CALC_STAMP) ] && [ "$$(cat $(CALC_STAMP))" = "$(CALC_V8)" ] || echo "$(CALC_V8)" > $(CALC_STAMP))

$(UOBJ)/calc/%.o: $(CALC_DIR)/%.c $(CALC_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(CALC_CFLAGS) -c -o $@ $<

$(UOBJ)/calc/cal_tad.o: $(TOP)/application/calendar/cal_tad.c $(CALC_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(CALC_CFLAGS) -c -o $@ $<

$(UOBJ)/calc/ui.o: $(TOP)/lib/libui/ui.c $(TOP)/include/ts/ui.h $(APP_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(CALC_CFLAGS) -c -o $@ $<

$(UOBJ)/calc/ui_prn.o: $(TOP)/lib/libui/ui_prn.c $(TOP)/include/ts/uiprn.h $(APP_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(CALC_CFLAGS) -c -o $@ $<

$(UOBJ)/calc/json.o: $(TOP)/lib/libjson/json.c $(APP_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(CALC_CFLAGS) -c -o $@ $<

$(UOBJ)/calc/tad_lnkvol.o: $(TOP)/lib/libtad/tad_lnkvol.c $(TOP)/include/ts/tadlnk.h $(APP_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(CALC_CFLAGS) -c -o $@ $<

$(UOBJ)/calc/tv_vop.o: $(TOP)/lib/libtv/tv_vop.c $(TOP)/include/ts/tvvop.h $(APP_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(CALC_CFLAGS) -c -o $@ $<

$(UOBJ)/calc/tv_work.o: $(TOP)/lib/libtv/tv_work.c $(TOP)/include/ts/tvwork.h $(APP_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(CALC_CFLAGS) -c -o $@ $<

$(UOBJ)/calc/tv_win.o $(UOBJ)/calc/tv_tray.o $(UOBJ)/calc/tv_rec.o: $(UOBJ)/calc/tv_%.o: $(TOP)/lib/libtv/tv_%.c $(APP_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(CALC_CFLAGS) -c -o $@ $<

$(UOBJ)/calc/shc_%.o: $(TOP)/lib/libshc/shc_%.c $(TOP)/include/ts/shc.h $(TOP)/include/ts/tvport.h $(APP_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(CALC_CFLAGS) -DTV_USER -c -o $@ $<

$(UOBJ)/calc/uuidtext.o: $(TOP)/lib/libuuid/uuidtext.c $(APP_HDRS)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(CALC_CFLAGS) -c -o $@ $<

$(UOBJ)/calc/calc_js.o: $(CALC_DIR)/calc_js.S $(wildcard $(CALC_DIR)/js/*.js)
	@mkdir -p $(dir $@)
	@echo 'AS  $@'
	@$(CC) $(ARCHFLAGS) -I$(CALC_DIR)/js -c -o $@ $<

ifeq ($(CALC_V8),1)
CALC_BIN     := $(UOBJ)/calc_v8.elf
# V8 を結んだプログラムは大きいので、試験用ディスクとシステムのボリュームを大きくする
ifneq ($(BROWSER_BLINK),1)
TEST_DISK_MB := 512
endif

$(CALC_BIN): $(CALC_COBJ) $(UOBJ)/calc/calc_js.o $(CALC_DIR)/calc_v8.cc $(CALC_DIR)/calc_eng.h $(CXXRT_LIB) $(PTH_LIB)
	@mkdir -p $(dir $@)
	@echo 'ENG $@'
	@TESSRONOS=$(abspath $(TOP)) LIBDIR=$(abspath $(CXXRT_OUT)) $(BROWSER_ARCH_ENV) bash $(CHROMIUM)/tools/browser/build.sh v8app \
		$(abspath $@) $(abspath $(CALC_DIR)/calc_v8.cc) $(abspath $(CALC_COBJ) $(UOBJ)/calc/calc_js.o)
else
CALC_BIN     := $(UOBJ)/calc_c.elf

$(CALC_BIN): $(CALC_COBJ) $(UOBJ)/calc/calc_ceval.o $(CXXRT_LIB) $(PTH_LIB) $(CXXRT_LD)
	@mkdir -p $(dir $@)
	@echo 'LD  $@'
	@$(call CXXRT_LINK,$@,$(CALC_COBJ) $(UOBJ)/calc/calc_ceval.o)
endif

$(CALC_REC): $(CALC_BIN) $(CALC_STAMP)
	@mkdir -p $(dir $@)
	@$(CROSS)strip -o $@ $<

EXTRA_RECS += $(CALC_REC)

# TACL(設計書 11.35.2): 台本を V8 で動かすプログラム tacl。application/tacl の C と C++(V8 を使う
# tacl_v8.cc のほか。お回しの route*.c もここに入る)と lib/libtacl を結び、V8 は tessron-chromium の
# build.sh v8app が結ぶ(基本表計算と同じ)。プログラム実身のレコード1。CMD_TACL=0 で外す(既定は BROWSER と同じ)。
# 外すと実身は実行形式なしで残る。台本が宣言したプログラム(spawn:名前)は擬似端末で起動する(lt_pty.c)
CMD_TACL     ?= $(BROWSER)
TACL_DIR     := $(TOP)/application/tacl
TACL_REC     := $(UOBJ)/rec/01a0d8c4-7ac1-7a01-8a01-7ac1a0000001_1.bin
ifeq ($(CMD_TACL),1)
TACL_CSRC    := $(wildcard $(TACL_DIR)/*.c)
TACL_CXSRC   := $(filter-out $(TACL_DIR)/tacl_v8.cc,$(wildcard $(TACL_DIR)/*.cc))
TACL_LSRC    := $(wildcard $(TOP)/lib/libtacl/*.c) $(TOP)/lib/libjson/json.c $(TOP)/lib/libui/ui.c \
		$(TOP)/lib/libtv/tv_func.c $(TOP)/lib/libtv/tv_vop.c $(TOP)/lib/libshc/shc_rt.c $(TOP)/lib/libshc/shc_wr.c \
		$(TOP)/lib/libshc/shc_rd.c $(TOP)/lib/libshc/shc_req.c $(TOP)/lib/libuuid/uuidtext.c \
		$(TOP)/lib/libtxc/txc.c $(TOP)/lib/libtxc/txc_tab.c $(TOP)/lib/libbpk/bpk_tron.c $(TOP)/lib/libbpk/bpk_jis.c 		$(LTERM_PTY_SRCS) $(TOP)/application/lterm/lterm.c
TACL_COBJ    := $(patsubst $(TACL_DIR)/%.c,$(UOBJ)/tacl/%.o,$(TACL_CSRC)) \
		$(patsubst $(TACL_DIR)/%.cc,$(UOBJ)/tacl/%.o,$(TACL_CXSRC)) \
		$(patsubst %.c,$(UOBJ)/tacl/lib/%.o,$(notdir $(TACL_LSRC))) $(UOBJ)/tacl/tacl_js.o $(UOBJ)/tacl/psx_stub.o
TACL_CFLAGS  := $(TSPOSIX_CFLAGS) -Wall -Wno-unused-parameter -Wno-format-truncation -Wno-stringop-truncation \
		-DTV_USER -MMD -MP
TACL_BIN     := $(UOBJ)/tacl.elf
# 台本の読み上げ(desk.speak)は画面読み上げと同じ音声合成(lib/libtts)。TTS=1 のときだけ結ぶ
ifeq ($(TTS),1)
TACL_CFLAGS  += -DTACL_TTS
TACL_TTS_LIB := $(TTS_LIB)
endif
$(UOBJ)/tacl/tacl_job.o: $(TTS_STAMP)

$(UOBJ)/tacl/%.o: $(TACL_DIR)/%.c
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(TACL_CFLAGS) -c -o $@ $<

$(UOBJ)/tacl/%.o: $(TACL_DIR)/%.cc
	@mkdir -p $(dir $@)
	@echo 'CXX $@'
	@$(CXX) $(TSPOSIX_CXXFLAGS) -Wall -Wno-unused-parameter -DTV_USER -MMD -MP -c -o $@ $<

define TACL_LIB_RULE
$(UOBJ)/tacl/lib/$(notdir $(1:.c=.o)): $(1)
	@mkdir -p $$(dir $$@)
	@echo 'CC  $$@'
	@$$(CC) $$(TACL_CFLAGS) -c -o $$@ $$<
endef
$(foreach s,$(TACL_LSRC),$(eval $(call TACL_LIB_RULE,$(s))))

# lt_pty.c と ts_home.c は POSIX のレイヤの呼出し(fs_ioctl・ts_spn_obj・ts_lkp_obj)を使う。tsposix の libc は持たないので、それだけを結ぶ
$(UOBJ)/tacl/psx_stub.o: $(TOP)/lib/libposix/$(UARCH_DIR)psx_stub.S
	@mkdir -p $(dir $@)
	@echo 'AS  $@'
	@$(CC) $(ARCHFLAGS) -I$(TOP)/include -I$(TOP)/config -c -o $@ $<

$(UOBJ)/tacl/tacl_js.o: $(TACL_DIR)/tacl_js.S $(wildcard $(TACL_DIR)/js/*.js)
	@mkdir -p $(dir $@)
	@echo 'AS  $@'
	@$(CC) $(ARCHFLAGS) -I$(TACL_DIR)/js -c -o $@ $<

-include $(patsubst %.o,%.d,$(filter-out $(UOBJ)/tacl/tacl_js.o $(UOBJ)/tacl/psx_stub.o,$(TACL_COBJ)))

$(TACL_BIN): $(TACL_COBJ) $(TACL_DIR)/tacl_v8.cc $(TACL_DIR)/tacl_host.h $(CXXRT_LIB) $(PTH_LIB) $(TLS_LIB) $(TACL_TTS_LIB)
	@mkdir -p $(dir $@)
	@echo 'ENG $@'
	@TESSRONOS=$(abspath $(TOP)) LIBDIR=$(abspath $(CXXRT_OUT)) $(BROWSER_ARCH_ENV) bash $(CHROMIUM)/tools/browser/build.sh v8app \
		$(abspath $@) $(abspath $(TACL_DIR)/tacl_v8.cc) $(abspath $(TACL_COBJ)) $(abspath $(TLS_LIB)) \
		$(if $(TACL_TTS_LIB),$(abspath $(TACL_TTS_LIB)))

$(TACL_REC): $(TACL_BIN)
	@mkdir -p $(dir $@)
	@$(CROSS)strip -o $@ $<

EXTRA_RECS += $(TACL_REC)
else
$(shell rm -f $(TACL_REC))
endif

$(CONSOLE_REC): $(CONSOLE_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

$(SERIAL_REC): $(SERIAL_ELF)
	@mkdir -p $(dir $@)
	@cp $< $@

# mozc の辞書実身のレコード1。mozc のデータセットをそのまま載せる。
# メタデータとレコード0は etc/def にある。MOZC=1 のときだけ(設計書 18.20)
MOZC_DATA ?= $(HOME)/mozc/src/bazel-bin/data_manager/oss/mozc.data
ifeq ($(MOZC),1)
DICT_REC   := $(UOBJ)/rec/01a0d8c4-5216-7f4a-8c27-1d5b3e9a6c02_1.bin
endif

$(DICT_REC): $(MOZC_DATA)
	@mkdir -p $(dir $@)
	@cp -f $< $@

# システムのボリューム: 定義実身と試験用の記録、書体・壁紙・時計・辞書のレコードを
# tools/mktsfs で TSFS の版数5のボリュームにしたもの。試験用ディスクの区画3になり、
# 起動時に実身の置き場として付く(設計書 11.15、11.17 の T7)。同じファイルは
# 区画2の FAT にも載せたままにしてある(FAT の試験と、区画3が無いときの置き場)
SYS_VOL    := $(OBJDIR)/sysvol.img
# 大きさは、明示されなければ載せる中身の合計に余裕を足して決める(mktsfs --size auto)。
# 明示されて足りなければ mktsfs がそう言って止まる。SYS_VOL_EXCLUDE は、共有の obj/rec に
# あっても、このビルドで有効でないプログラムのレコードとして載せないファイルの名前。
# Raspberry Pi のカードの像の大きさは、browser.mk より前で決めてある
SYS_VOL_SIZE ?= auto
SYS_VOL_EXCLUDE ?=
SYS_VOL_STAMP := $(OBJDIR)/sysvol_size.stamp
$(shell mkdir -p $(OBJDIR); [ -f $(SYS_VOL_STAMP) ] && [ "$$(cat $(SYS_VOL_STAMP))" = "$(SYS_VOL_SIZE)" ] || echo "$(SYS_VOL_SIZE)" > $(SYS_VOL_STAMP))
TSFS_TOOLS  := $(TOP)/tools/mktsfs $(wildcard $(TOP)/tools/tsfs_py/*.py)

# 版(R1.000 の形: R、桁数の決まらない整数、点、3桁)。プログラムの版はプログラム実身の
# メタデータ tessronos.program.version に書く(etc/def)。TS_VERSION はシステムの版で、
# システムの実身の OB_SYS_INFO に VERSION として出る
TS_VERSION   ?= R1.700
VER_STAMP    := $(OBJDIR)/version.stamp
$(shell mkdir -p $(OBJDIR); [ -f $(VER_STAMP) ] && [ "$$(cat $(VER_STAMP))" = "$(TS_VERSION)" ] || echo "$(TS_VERSION)" > $(VER_STAMP))
$(OBJDIR)/peripheral_kernel/obj/obsys.o: $(VER_STAMP)
$(OBJDIR)/peripheral_kernel/obj/obsys.o: CFLAGS += -DTS_VERSION='"$(TS_VERSION)"'

# アプリのパッケージ(.tpk): make pkg PKG=<プログラムの id か UUID> で $(UOUT)/pkg/<id>.tpk。
# 版はプログラム実身のメタデータに書いてあるもの
PKG ?=
pkg: $(CLOCK_REC) $(CONSOLE_REC) $(SERIAL_REC) $(MS_REC) $(XFC_REC) $(BKP_REC) $(ENV_RECS) $(CAL_REC) $(RTM_REC) $(CALC_REC)
	@test -n "$(PKG)" || { echo 'usage: make pkg PKG=<program id>'; exit 1; }
	@mkdir -p $(UOUT)/pkg
	@python3 $(TOP)/tools/mktpk.py --from $(TOP)/etc/def --from $(TOP)/etc/xtad --from $(UOBJ)/rec --program $(PKG) -o $(UOUT)/pkg/$(PKG).tpk

# イメージに組み込むアプリのパッケージ(.tpk)。既定は etc/pkg/ に置いたもので、
# make PKGS="a.tpk b.tpk" で直に指定もできる。tools/pkgstage.py が実身を $(PKG_STAGE) に
# 展開し、そのプログラムへの仮身を足したプログラム箱を作る。mktsfs の --over で、
# そのプログラム箱が etc/def のものに代わる(システム環境設定から取り込んだときと
# 同じ形になる)。Raspberry Pi 4 の像のものは rpi4.mk が決める(etc/pkg/rpi4/)
ifeq ($(TARGET),_RPI4_)
PKGS ?=
else ifeq ($(ARCH),x86_64)
# etc/pkg/ のパッケージのプログラムは AArch64 のもの。x86-64 のものは etc/pkg/x64/ に置く
PKGS ?= $(wildcard $(TOP)/etc/pkg/x64/*.tpk)
else
PKGS ?= $(wildcard $(TOP)/etc/pkg/*.tpk)
endif
PKG_STAGE := $(UOBJ)/pkgstage
PKG_BOX   := $(TOP)/etc/def/01a0d6d1-08cf-750a-8479-73bdcfc4823c_0.xtad
PKG_STAMP := $(UOBJ)/pkgs.stamp
$(shell mkdir -p $(UOBJ); [ -f $(PKG_STAMP) ] && [ "$$(cat $(PKG_STAMP))" = "$(strip $(PKGS))" ] || echo "$(strip $(PKGS))" > $(PKG_STAMP))
ifneq ($(strip $(PKGS)),)
PKG_OVER  := --over $(PKG_STAGE)
PKG_HOLD  := --hold $(PKG_STAGE)
PKG_DONE  := $(PKG_STAGE)/.done
$(PKG_DONE): $(PKGS) $(PKG_BOX) $(PKG_STAMP) $(TOP)/tools/pkgstage.py
	@python3 $(TOP)/tools/pkgstage.py --box $(PKG_BOX) --out $(PKG_STAGE) $(PKGS)
	@touch $@
else
PKG_OVER  :=
PKG_HOLD  :=
PKG_DONE  :=
endif

# wpa_supplicant のプロセス(WIFI=1 WPA_MODE=proc、設計書 9.6.11)
include wpaproc.mk

$(SYS_VOL): $(TSFS_TOOLS) $(CLOCK_REC) $(CONSOLE_REC) $(SERIAL_REC) $(MS_REC) $(XFC_REC) $(BKP_REC) $(ENV_RECS) $(DICT_REC) $(EXTRA_RECS) $(SYS_RECS) $(KTEST_XTAD) $(KTEST_DEF) $(PKG_DONE) $(PKG_STAMP) $(SYS_VOL_STAMP)
	@mkdir -p $(dir $@)
	@rm -f $@
	@python3 $(TOP)/tools/mktsfs -q -L "TessronOS system" --size $(SYS_VOL_SIZE) \
	  $(addprefix --exclude ,$(SYS_VOL_EXCLUDE)) \
	  $(PKG_OVER) $(CMD_OVER) $(WIFI_OVER) --from $(TOP)/etc/def --from $(TOP)/etc/xtad --from $(UOBJ)/rec --from $(UOBJ)/rec/sys \
	  --from $(SYS_MAN_DIR) \
	  --hold $(TOP)/etc/def --hold $(TOP)/etc/xtad $(PKG_HOLD) $(WPAP_HOLD) \
	  --sysbox 01a0d8c4-5211-7c52-9e0a-3b61d27f4c85 $@

$(SYS_VOL): $(CMD_V8_REC)

# 試験が起こすプロセス(tests/uprog)。/boot に SVCPROG.ELF として載り、ktest_svcio が
# ファイル・マウント・ソケットの SVC を EL0 から通す
SVCPROG_ELF := $(UOBJ)/svcprog.elf

$(SVCPROG_ELF): $(APP_HDRS) $(LIBTS_SRCS) $(TOP)/tests/uprog/svcprog.c $(USER_LD) $(TOP)/include/ts/svc.h \
		$(TOP)/include/ts/uapp.h $(TOP)/include/ts/soapp.h $(TOP)/include/ts/fs.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(APP_CFLAGS) -o $@ $(LIBTS_SRCS) $(TOP)/lib/libposix/$(UARCH_DIR)psx_stub.S $(TOP)/tests/uprog/svcprog.c

# 試験が起こすプロセス(tests/uprog/gpprog.c)。/boot に GPPROG.ELF として載り、ktest_gl が
# GPU の SVC(クラス10、include/ts/gpuapp.h)を EL0 から通す
GPPROG_ELF := $(UOBJ)/gpprog.elf

$(GPPROG_ELF): $(APP_HDRS) $(LIBTS_SRCS) $(TOP)/tests/uprog/gpprog.c $(USER_LD)
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(APP_CFLAGS) -o $@ $(LIBTS_SRCS) $(TOP)/tests/uprog/gpprog.c

EXTRA_BOOT_FILES += $(GPPROG_ELF)

# 試験が起こすプロセス(tests/uprog/shcprog.c)。/boot に SHCPROG.ELF として載り、ktest_shc と
# 図形・文章の試験が、ほかのプロセスとして中身の実身(設計書 10.11.3)を読む。newlib を使う
SHCPROG_ELF := $(UOBJ)/shcprog.elf

$(SHCPROG_ELF): $(APP_HDRS) $(MS_LIBTS) $(TOP)/tests/uprog/shcprog.c $(TOP)/tests/uprog/shcprog.h $(SHC_SRCS) $(SHC_HDRS) $(TOP)/lib/libui/ui_libc.c $(USER_LD) $(TOP)/include/ts/svc.h
	@mkdir -p $(dir $@)
	@echo 'CC  $@'
	@$(CC) $(ENV_CFLAGS) -DTV_USER -o $@ $(MS_LIBTS) $(TOP)/tests/uprog/shcprog.c $(SHC_SRCS) $(TOP)/lib/libui/ui_libc.c -lc -lgcc

EXTRA_BOOT_FILES += $(SHCPROG_ELF)
# 縦書きの試験が読む見本の文書(20字×20行のマス目の用紙オーバーレイを持つ)
EXTRA_BOOT_FILES += $(TOP)/tests/ktest/data/genko.xtad
# 書体の試験が TrueType の字形を読むための書体(書体箱には入れない: TEST_FONTS)
EXTRA_BOOT_FILES += $(TEST_FONTS)

$(SD_CARD): $(TOP)/tools/mksd.py $(TOP)/tools/mkfat.py $(SYS_VOL) $(USER_ELF)
	@mkdir -p $(dir $@)
	@python3 $(TOP)/tools/mksd.py --sys $(SYS_VOL) --boot-mb 64 --scratch-mb 16 $@ $(USER_ELF)
	@truncate -s $$(( $(SD_CARD_SECTORS) * 512 )) $@

$(TEST_DISK): $(TOP)/tools/mkdisk.py $(TOP)/tools/mkfat.py $(SYS_VOL) $(USER_ELF) $(SVCPROG_ELF) $(EXTRA_BOOT_FILES) $(CLOCK_REC) $(CONSOLE_REC) $(SERIAL_REC) $(MS_REC) $(XFC_REC) $(BKP_REC) $(ENV_RECS) $(DICT_REC) $(EXTRA_RECS) $(SYS_RECS) $(KTEST_XTAD) $(KTEST_DEF) $(TEST_DISK_STAMP)
	@mkdir -p $(dir $@)
	@cp $(USER_ELF) $(UOBJ)/init.elf
	@python3 $(TOP)/tools/mkdisk.py --sys $(SYS_VOL) --sys-room $(TEST_DISK_ROOM) $@ $(TEST_DISK_MB) $(USER_ELF) $(UOBJ)/init.elf $(SVCPROG_ELF) $(EXTRA_BOOT_FILES) $(CLOCK_REC) $(CONSOLE_REC) $(SERIAL_REC) $(MS_REC) $(XFC_REC) $(BKP_REC) $(ENV_RECS) $(DICT_REC) $(EXTRA_RECS) \
	  $$(ls $(UOBJ)/rec/sys/*.bin 2>/dev/null) $(KTEST_XTAD) $(KTEST_DEF)

test: $(EXE_FILE).elf $(TEST_DEPS)
	QEMU="$(QEMU)" HOST_PY="$(HOST_PY)" bash $(TOP)/tools/qemu_run.sh $(TEST_EXPECT) $(TEST_SERVER) -- $(QEMU_FLAGS) $(TEST_DRIVE) -kernel $<

# 電源断の試験(設計書 11.14.6): make KTEST=1 KTONLY=tsfscut BUILD_ID=cut powercut。
# 区画1のネイティブのボリュームを変え続ける機械を、途中の好きなところで殺し、
# fsck.tsfs に誤りが無いこと、--fix --relink の後に何も残らないことを見る
PCUT_RUNS ?= 5
powercut: $(EXE_FILE).elf $(TEST_DEPS)
	QEMU="$(QEMU)" python3 $(TOP)/tools/tsfs_powercut.py --runs $(PCUT_RUNS) --disk $(TEST_DISK) 	  -- $(QEMU_FLAGS) $(TEST_DRIVE) -kernel $<

# 設計書の検査: 実身化の確認の表(設計書 18.19)
docs-check:
	python3 $(TOP)/tools/check_bt2.py

# SD カードの像(設計書 13.6、docs/design/03-platform.md 3.3・3.5): make TARGET=_RPI5_ [KTEST=1] BUILD_ID=<id> sdimg で
# $(OBJDIR)/sd.img。区画1(FAT32)に起動のもの(config.txt、デバイスツリー、
# tessronos.img)と試験用ディスクの FAT と同じファイル、区画2にシステムのボリューム。
# KTEST=1 では区画3に試験が初期化してよい作業用の区画(SD_SCRATCH_MB、0 で無し)を足す。
# Raspberry Pi Imager の「カスタムイメージを使う」などでカードに書く。
# 同じ像が Raspberry Pi 5 と Compute Module 5(eMMC 付きと Lite、CM5IO)の両方で起動する。
# config.txt の [cm5] と [board-type=0x1a] の条件でファームウェアがデバイスツリーを
# 選び、CM5 ではコンソールを 40 ピンヘッダへ移す(cmdline-cm5.txt)。CM5 の eMMC へは
# rpiboot で大容量記憶として見せてから同じ像を書く。
# デバイスツリーはファームウェアの配布物から一度だけ取ってくる(再配布しないので
# リポジトリには置かない)。RPI_DTB=...、CM5_DTB=...、CM5L_DTB=... で手元のものを指してもよい
RPI_DTB_BASE ?= https://github.com/raspberrypi/firmware/raw/master/boot
RPI_DTB     ?= obj/boot/bcm2712-rpi-5-b.dtb
RPI_D0_DTB  ?= obj/boot/bcm2712d0-rpi-5-b.dtb
RPI500_DTB  ?= obj/boot/bcm2712-rpi-500.dtb
CM5_DTB     ?= obj/boot/bcm2712-rpi-cm5-cm5io.dtb
CM5L_DTB    ?= obj/boot/bcm2712-rpi-cm5l-cm5io.dtb
SD_IMG      := $(OUTDIR)/sd.img
SD_STAGE    := $(OBJDIR)/sdboot
ifeq ($(KTEST),1)
SD_SCRATCH_MB ?= 16
else
SD_SCRATCH_MB ?= 0
endif
# 区画1(FAT32)。Blink 入りのブラウザと V8 入りの表計算のレコードで 256MB を超える
SD_BOOT_MB  ?= 512

obj/boot/bcm2712-%.dtb obj/boot/bcm2712d0-%.dtb:
	@mkdir -p $(dir $@)
	@echo 'GET $@'
	@curl -fsSL -o $@.part $(RPI_DTB_BASE)/$(notdir $@) && mv $@.part $@

ifeq ($(TARGET),_RPI4_)
# Raspberry Pi 4、400、Compute Module 4 の像(docs/design/03-platform.md 3.6.3):
# make TARGET=_RPI4_ [DESKTOP=1] [MOZC=1] [KTEST=1] BUILD_ID=<id> sdimg で $(OBJDIR)/sd.img。
# Pi 4 系の EEPROM のブートローダは区画1の start4.elf と fixup4.dat を読み、それが
# config.txt(etc/boot/config-rpi4.txt)の [pi4]・[pi400]・[cm4] の節でデバイスツリーを
# 選んでカーネルを読み込む。ファームウェアのファイルと overlays/disable-bt.dtbo も
# 配布物から一度だけ取ってくる(Broadcom のライセンスのもとでバイナリとしてだけ
# 再配布できるものなので、リポジトリには置かない)。RPI4_FW=<ディレクトリ> で手元の
# ファームウェアの boot ディレクトリを指してもよい
RPI4_FW     ?= obj/boot
RPI4_FW_FILES := $(RPI4_FW)/start4.elf $(RPI4_FW)/fixup4.dat $(RPI4_FW)/bcm2711-rpi-4-b.dtb \
		 $(RPI4_FW)/bcm2711-rpi-400.dtb $(RPI4_FW)/bcm2711-rpi-cm4.dtb $(RPI4_FW)/disable-bt.dtbo

obj/boot/bcm2711-%.dtb:
	@mkdir -p $(dir $@)
	@echo 'GET $@'
	@curl -fsSL -o $@.part $(RPI_DTB_BASE)/$(notdir $@) && mv $@.part $@

obj/boot/start4.elf obj/boot/fixup4.dat:
	@mkdir -p $(dir $@)
	@echo 'GET $@'
	@curl -fsSL -o $@.part $(RPI_DTB_BASE)/$(notdir $@) && mv $@.part $@

obj/boot/disable-bt.dtbo:
	@mkdir -p $(dir $@)
	@echo 'GET $@'
	@curl -fsSL -o $@.part $(RPI_DTB_BASE)/overlays/$(notdir $@) && mv $@.part $@

# LCD=<名前>(rpi4.mk): 起動の設定に液晶の画面の設定を足したもの。LCD が変われば作り直す
ifneq ($(LCD),)
RPI4_LCD_STAMP := $(OBJDIR)/lcd.stamp
$(shell mkdir -p $(OBJDIR); [ -f $(RPI4_LCD_STAMP) ] && [ "$$(cat $(RPI4_LCD_STAMP))" = "$(LCD)" ] || echo "$(LCD)" > $(RPI4_LCD_STAMP))
$(RPI4_CONFIG): $(TOP)/etc/boot/config-rpi4.txt $(RPI4_LCD_TXT) $(RPI4_LCD_STAMP)
	@mkdir -p $(dir $@)
	@cat $(TOP)/etc/boot/config-rpi4.txt $(RPI4_LCD_TXT) > $@
endif

$(SD_IMG): $(EXE_FILE).img $(RPI4_FW_FILES) $(RPI4_CONFIG) \
	   $(TOP)/tools/mksd.py $(TOP)/tools/mkdisk.py \
	   $(TOP)/tools/mkfat.py $(SYS_VOL) $(USER_ELF) $(SVCPROG_ELF) $(CLOCK_REC) $(CONSOLE_REC) $(SERIAL_REC) \
	   $(MS_REC) $(XFC_REC) $(BKP_REC) $(ENV_RECS) $(DICT_REC) $(EXTRA_RECS) $(SYS_RECS) $(KTEST_XTAD) $(KTEST_DEF)
	@rm -rf $(SD_STAGE) && mkdir -p $(SD_STAGE)
	@cp $(USER_ELF) $(SD_STAGE)/init.elf
	@python3 $(TOP)/tools/mksd.py --sys $(SYS_VOL) --boot-mb $(SD_BOOT_MB) --scratch-mb $(SD_SCRATCH_MB) $@ \
	  tessronos.img=$(EXE_FILE).img config.txt=$(RPI4_CONFIG) \
	  $(RPI4_FW)/start4.elf $(RPI4_FW)/fixup4.dat \
	  $(RPI4_FW)/bcm2711-rpi-4-b.dtb $(RPI4_FW)/bcm2711-rpi-400.dtb $(RPI4_FW)/bcm2711-rpi-cm4.dtb \
	  overlays/disable-bt.dtbo=$(RPI4_FW)/disable-bt.dtbo \
	  $(USER_ELF) $(SD_STAGE)/init.elf $(SVCPROG_ELF) $(CLOCK_REC) $(CONSOLE_REC) $(SERIAL_REC) $(MS_REC) \
	  $(XFC_REC) $(BKP_REC) $(ENV_RECS) $(DICT_REC) $(EXTRA_RECS) $$(ls $(UOBJ)/rec/sys/*.bin 2>/dev/null) $(KTEST_XTAD) $(KTEST_DEF) \
	  > $(SD_STAGE)/mksd.log || { cat $(SD_STAGE)/mksd.log; rm -f $@; exit 1; }
	@tail -1 $(SD_STAGE)/mksd.log
	@rm -rf $(SD_STAGE)

sdimg: $(SD_IMG)

ifneq ($(filter /dev/%,$(SD)),)
# SD が TessronOS で接続した媒体(/dev/uda、/dev/sda)なら、イメージ全体をそこへ書く。書く前に媒体の名前と
# 大きさと今の中身を示し、yes と答えたときだけ書く(SD_YES=1 で尋ねない。tools/sdwrite.py、設計書 12.2.3)
sd: $(SD_IMG) $(TOP)/tools/sdwrite.py
	python3 $(TOP)/tools/sdwrite.py $(if $(filter 1,$(SD_YES)),--yes) $(SD_IMG) $(SD)
else
# 書き込んだカードの区画1のカーネルと起動の設定だけを差し替える(make TARGET=_RPI4_ sd SD=/mnt/e)
sd: $(EXE_FILE).img $(RPI4_FW_FILES) $(RPI4_CONFIG)
	@test -n "$(SD)" || { echo 'usage: make TARGET=_RPI4_ sd SD=<mount point of the FAT partition>'; exit 1; }
	cp $(EXE_FILE).img "$(SD)/tessronos.img"
	cp $(RPI4_CONFIG) "$(SD)/config.txt"
	cp $(RPI4_FW)/start4.elf $(RPI4_FW)/fixup4.dat $(RPI4_FW)/bcm2711-rpi-4-b.dtb \
	   $(RPI4_FW)/bcm2711-rpi-400.dtb $(RPI4_FW)/bcm2711-rpi-cm4.dtb "$(SD)/"
	mkdir -p "$(SD)/overlays" && cp $(RPI4_FW)/disable-bt.dtbo "$(SD)/overlays/"
endif

# QEMU の raspi4b(設計書 03-platform.md 3.6.4)。カードの像は QEMU が求める2のべき乗の
# 大きさに後ろを疎に伸ばした写しにする(控えの GPT は、実機に焼いたときと同じく途中に残る)。
# make TARGET=_RPI4_ [KTEST=1] BUILD_ID=<id> qemu-rpi4 で起動し(Ctrl-A X で終了)、
# make TARGET=_RPI4_ KTEST=1 BUILD_ID=<id> test-rpi4 で試験を走らせる
RPI4_QEMU_SD := $(OUTDIR)/sd_qemu.img
RPI4_QEMU_SD_MB ?= 512

$(RPI4_QEMU_SD): $(SD_IMG)
	@cp --sparse=always $< $@
	@truncate -s $(RPI4_QEMU_SD_MB)M $@

# QEMU の raspi4b はカードを EMMC2 ではなく古い EMMC に繋ぐので、起動引数でそちらを使わせる
RPI4_QEMU_ARGS = $(RPI4_QEMU_FLAGS) -kernel $(EXE_FILE).img -dtb $(RPI4_QEMU_DTB) \
	-drive file=$(RPI4_QEMU_SD),if=sd,format=raw -append "tessronos.sd=emmc $(RPI4_QEMU_DWC2)" $(RPI4_QEMU_USB)

qemu-rpi4: $(EXE_FILE).img $(RPI4_QEMU_SD) $(RPI4_QEMU_DTB)
	$(QEMU) $(RPI4_QEMU_ARGS) -serial mon:stdio

test-rpi4: $(EXE_FILE).img $(RPI4_QEMU_SD) $(RPI4_QEMU_DTB)
	QEMU="$(QEMU)" bash $(TOP)/tools/qemu_run.sh -t $(TEST_TMO) -e "$(if $(filter 1,$(KTEST)),KTEST SUMMARY,TessronOS: > init)" \
	  -f "FAIL" -q $(TOP)/tools/qemu_qmp.py -- $(RPI4_QEMU_ARGS)

.PHONY: qemu-rpi4 test-rpi4
else ifeq ($(ARCH),x86_64)
# KTEST=1 では、QEMU virt の試験用ディスクと同じく、試験が起こすプログラムと見本も区画1に載せる
X64_KT_BOOT = $(if $(filter 1,$(KTEST)),$(EXTRA_BOOT_FILES))
# x64 の PC のディスクのイメージ(docs/design/03-platform.md 3.10): make TARGET=_X64_ [DESKTOP=1] BUILD_ID=<id> sdimg で
# $(OBJDIR)/sd.img。区画1は EFI システム区画(FAT32)で、UEFI のローダ(EFI/BOOT/BOOTX64.EFI)、カーネル(tessronos.elf)、
# 起動の設定(cmdline.txt)と、試験用ディスクの FAT と同じファイル。区画2はシステムのボリューム(nvmea1)。
# USB メモリか NVMe の SSD にそのまま書く。QEMU では NVMe として挿す(x64.mk の qemu-x64-disk、test)
# 記録の区画(SD_LOG_MB、FAT32、ラベル TSLOG)を区画1の直後に置き、表の最後の項目にする。ローダとカーネルが
# EFI/TESSRON の記録をその TESSRON にも書き、Windows のエクスプローラで取り出せる(取り外せる装置では ESP が見えないため)
SD_LOG_MB ?= 64
$(SD_IMG): $(EXE_FILE).elf $(OBJDIR)/BOOTX64.EFI $(TOP)/tools/mksd.py $(TOP)/tools/mkdisk.py \
	   $(TOP)/tools/mkfat.py $(SYS_VOL) $(USER_ELF) $(SVCPROG_ELF) $(CLOCK_REC) $(CONSOLE_REC) $(SERIAL_REC) \
	   $(MS_REC) $(XFC_REC) $(BKP_REC) $(ENV_RECS) $(DICT_REC) $(EXTRA_RECS) $(SYS_RECS) $(KTEST_XTAD) $(KTEST_DEF) \
	   $(X64_KT_BOOT)
	@rm -rf $(SD_STAGE) && mkdir -p $(SD_STAGE)
	@cp $(USER_ELF) $(SD_STAGE)/init.elf
	@printf '%s\n' "$(X64_CMDLINE)" > $(SD_STAGE)/cmdline.txt
	@python3 $(TOP)/tools/mksd.py --esp --sys $(SYS_VOL) --boot-mb $(SD_BOOT_MB) --scratch-mb $(SD_SCRATCH_MB) --log-mb $(SD_LOG_MB) $@ \
	  EFI/BOOT/BOOTX64.EFI=$(OBJDIR)/BOOTX64.EFI tessronos.elf=$(EXE_FILE).elf $(SD_STAGE)/cmdline.txt \
	  $(USER_ELF) $(SD_STAGE)/init.elf $(SVCPROG_ELF) $(CLOCK_REC) $(CONSOLE_REC) $(SERIAL_REC) $(MS_REC) \
	  $(XFC_REC) $(BKP_REC) $(ENV_RECS) $(DICT_REC) $(EXTRA_RECS) $$(ls $(UOBJ)/rec/sys/*.bin 2>/dev/null) $(KTEST_XTAD) $(KTEST_DEF) \
	  $(X64_KT_BOOT) > $(SD_STAGE)/mksd.log || { cat $(SD_STAGE)/mksd.log; rm -f $@; exit 1; }
	@tail -1 $(SD_STAGE)/mksd.log
	@rm -rf $(SD_STAGE)

sdimg: $(SD_IMG)

# x64 のディスクのイメージを、TessronOS で接続した USB のディスクに書く(make TARGET=_X64_ sd SD=/dev/uda、
# tools/sdwrite.py、設計書 12.2.3)
sd: $(SD_IMG) $(TOP)/tools/sdwrite.py
	@test -n "$(filter /dev/%,$(SD))" || { echo 'usage: make TARGET=_X64_ sd SD=/dev/<a medium put in>'; exit 1; }
	python3 $(TOP)/tools/sdwrite.py $(if $(filter 1,$(SD_YES)),--yes) $(SD_IMG) $(SD)
else
$(SD_IMG): $(EXE_FILE).img $(RPI_DTB) $(CM5_DTB) $(CM5L_DTB) $(TOP)/etc/boot/config.txt $(TOP)/etc/boot/cmdline-cm5.txt \
	   $(TOP)/tools/mksd.py $(TOP)/tools/mkdisk.py \
	   $(TOP)/tools/mkfat.py $(SYS_VOL) $(USER_ELF) $(SVCPROG_ELF) $(CLOCK_REC) $(CONSOLE_REC) $(SERIAL_REC) \
	   $(MS_REC) $(XFC_REC) $(BKP_REC) $(ENV_RECS) $(DICT_REC) $(EXTRA_RECS) $(SYS_RECS) $(KTEST_XTAD) $(KTEST_DEF)
	@rm -rf $(SD_STAGE) && mkdir -p $(SD_STAGE)
	@cp $(EXE_FILE).img $(SD_STAGE)/tessronos.img
	@cp $(TOP)/etc/boot/config.txt $(SD_STAGE)/config.txt
	@if [ "$(RP1_CONSOLE)" = 1 ] || [ "$(RP1_UART)" = 1 ]; then echo 'enable_rp1_uart=1' >> $(SD_STAGE)/config.txt; fi
	@cp $(TOP)/etc/boot/cmdline-cm5.txt $(SD_STAGE)/cmdline-cm5.txt
	@$(if $(RPI_CMDLINE),printf '%s\n' "$(RPI_CMDLINE)" > $(SD_STAGE)/cmdline.txt,:)
	@cp $(RPI_DTB) $(SD_STAGE)/bcm2712-rpi-5-b.dtb
	@cp $(RPI_D0_DTB) $(SD_STAGE)/bcm2712d0-rpi-5-b.dtb
	@cp $(RPI500_DTB) $(SD_STAGE)/bcm2712-rpi-500.dtb
	@cp $(CM5_DTB) $(SD_STAGE)/bcm2712-rpi-cm5-cm5io.dtb
	@cp $(CM5L_DTB) $(SD_STAGE)/bcm2712-rpi-cm5l-cm5io.dtb
	@cp $(USER_ELF) $(SD_STAGE)/init.elf
	@python3 $(TOP)/tools/mksd.py --sys $(SYS_VOL) --boot-mb $(SD_BOOT_MB) --scratch-mb $(SD_SCRATCH_MB) $@ \
	  $(SD_STAGE)/tessronos.img $(SD_STAGE)/config.txt $(SD_STAGE)/cmdline-cm5.txt $(if $(RPI_CMDLINE),$(SD_STAGE)/cmdline.txt) \
	  $(SD_STAGE)/bcm2712-rpi-5-b.dtb $(SD_STAGE)/bcm2712d0-rpi-5-b.dtb $(SD_STAGE)/bcm2712-rpi-500.dtb $(SD_STAGE)/bcm2712-rpi-cm5-cm5io.dtb $(SD_STAGE)/bcm2712-rpi-cm5l-cm5io.dtb \
	  $(USER_ELF) $(SD_STAGE)/init.elf $(SVCPROG_ELF) $(CLOCK_REC) $(CONSOLE_REC) $(SERIAL_REC) $(MS_REC) \
	  $(XFC_REC) $(BKP_REC) $(ENV_RECS) $(DICT_REC) $(EXTRA_RECS) $$(ls $(UOBJ)/rec/sys/*.bin 2>/dev/null) $(KTEST_XTAD) $(KTEST_DEF) \
	  > $(SD_STAGE)/mksd.log || { cat $(SD_STAGE)/mksd.log; rm -f $@; exit 1; }
	@tail -1 $(SD_STAGE)/mksd.log
	@rm -rf $(SD_STAGE)

sdimg: $(SD_IMG)

ifneq ($(filter /dev/%,$(SD)),)
# SD が TessronOS で接続した媒体(/dev/uda、/dev/sda)なら、イメージ全体をそこへ書く。書く前に媒体の名前と
# 大きさと今の中身を示し、yes と答えたときだけ書く(SD_YES=1 で尋ねない。tools/sdwrite.py、設計書 12.2.3)
sd: $(SD_IMG) $(TOP)/tools/sdwrite.py
	python3 $(TOP)/tools/sdwrite.py $(if $(filter 1,$(SD_YES)),--yes) $(SD_IMG) $(SD)
else
# 書き込んだカードの区画1のカーネルと起動の設定だけを差し替える(make TARGET=_RPI5_ sd SD=/mnt/e)
sd: $(EXE_FILE).img $(RPI_DTB) $(RPI_D0_DTB) $(RPI500_DTB) $(CM5_DTB) $(CM5L_DTB)
	@test -n "$(SD)" || { echo 'usage: make TARGET=_RPI5_ sd SD=<mount point of the FAT partition>'; exit 1; }
	cp $(EXE_FILE).img "$(SD)/tessronos.img"
	cp $(TOP)/etc/boot/config.txt "$(SD)/config.txt"
	cp $(TOP)/etc/boot/cmdline-cm5.txt "$(SD)/cmdline-cm5.txt"
	cp $(RPI_DTB) "$(SD)/bcm2712-rpi-5-b.dtb"
	cp $(RPI_D0_DTB) "$(SD)/bcm2712d0-rpi-5-b.dtb"
	cp $(RPI500_DTB) "$(SD)/bcm2712-rpi-500.dtb"
	cp $(CM5_DTB) "$(SD)/bcm2712-rpi-cm5-cm5io.dtb"
	cp $(CM5L_DTB) "$(SD)/bcm2712-rpi-cm5l-cm5io.dtb"
endif
endif

# システムのバージョンアップ用のパッケージ(.tpk、設計書 11.8): make TARGET=<機種> [イメージと同じ指定] BUILD_ID=<id> sysup で
# $(OBJDIR)/TessronOS-<機種の名前>-$(TS_VERSION).tpk(機種の名前は Pi5、Pi4、x64、QEMU)。システムのボリュームに載る実身(mktsfs と同じ --over・--from・--exclude。
# 組み込みのアプリのパッケージ PKGS は除く)と、etc/xtad の実身のうちプログラムが原紙として名指すもの、
# その機種の起動のファイル(区画1・ESP に置くもの)をまとめる。〈バージョン〉の一覧に落とすと入る
SYSUP_STAGE := $(OBJDIR)/sysupboot
ifeq ($(TARGET),_RPI5_)
SYSUP_MACHINE := rpi5
SYSUP_NAME := Pi5
SYSUP_BOOT_DEPS := $(EXE_FILE).img $(RPI_DTB) $(RPI_D0_DTB) $(RPI500_DTB) $(CM5_DTB) $(CM5L_DTB) $(TOP)/etc/boot/config.txt $(TOP)/etc/boot/cmdline-cm5.txt
SYSUP_BOOT = --boot tessronos.img=$(EXE_FILE).img --boot config.txt=$(SYSUP_STAGE)/config.txt \
	--boot cmdline-cm5.txt=$(TOP)/etc/boot/cmdline-cm5.txt \
	--boot bcm2712-rpi-5-b.dtb=$(RPI_DTB) --boot bcm2712d0-rpi-5-b.dtb=$(RPI_D0_DTB) --boot bcm2712-rpi-500.dtb=$(RPI500_DTB) --boot bcm2712-rpi-cm5-cm5io.dtb=$(CM5_DTB) \
	--boot bcm2712-rpi-cm5l-cm5io.dtb=$(CM5L_DTB) --boot init.elf=$(USER_ELF)
else ifeq ($(TARGET),_RPI4_)
SYSUP_MACHINE := rpi4
SYSUP_NAME := Pi4
SYSUP_BOOT_DEPS := $(EXE_FILE).img $(RPI4_FW_FILES) $(RPI4_CONFIG)
SYSUP_BOOT = --boot tessronos.img=$(EXE_FILE).img --boot config.txt=$(RPI4_CONFIG) \
	--boot start4.elf=$(RPI4_FW)/start4.elf --boot fixup4.dat=$(RPI4_FW)/fixup4.dat \
	--boot bcm2711-rpi-4-b.dtb=$(RPI4_FW)/bcm2711-rpi-4-b.dtb --boot bcm2711-rpi-400.dtb=$(RPI4_FW)/bcm2711-rpi-400.dtb \
	--boot bcm2711-rpi-cm4.dtb=$(RPI4_FW)/bcm2711-rpi-cm4.dtb \
	--boot overlays/disable-bt.dtbo=$(RPI4_FW)/disable-bt.dtbo --boot init.elf=$(USER_ELF)
else ifeq ($(TARGET),_X64_)
SYSUP_MACHINE := x64
SYSUP_NAME := x64
SYSUP_BOOT_DEPS := $(EXE_FILE).elf $(OBJDIR)/BOOTX64.EFI
SYSUP_BOOT = --boot EFI/BOOT/BOOTX64.EFI=$(OBJDIR)/BOOTX64.EFI --boot tessronos.elf=$(EXE_FILE).elf \
	--boot init.elf=$(USER_ELF) --boot-keep cmdline.txt=$(SYSUP_STAGE)/cmdline.txt
else
SYSUP_MACHINE := qemu_virt
SYSUP_NAME := QEMU
SYSUP_BOOT_DEPS :=
SYSUP_BOOT = --boot init.elf=$(USER_ELF)
endif
SYSUP_TPK := $(OUTDIR)/TessronOS-$(SYSUP_NAME)-$(TS_VERSION).tpk

# システムの実身の集め方: .tpk と、システムのボリュームが持つ一覧(システムの箱のレコード1)で同じにする
SYS_SET_DEPS := $(TOP)/tools/mktpk.py $(TSFS_TOOLS) $(CLOCK_REC) $(CONSOLE_REC) $(SERIAL_REC) $(MS_REC) \
	      $(XFC_REC) $(BKP_REC) $(ENV_RECS) $(DICT_REC) $(EXTRA_RECS) $(SYS_RECS) $(KTEST_XTAD) $(KTEST_DEF) \
	      $(CMD_V8_REC) $(CMD_DONE) $(WIFI_DONE) $(WPAP_DONE) $(VER_STAMP)
SYS_SET_ARGS = --system --machine $(SYSUP_MACHINE) --arch $(ARCH) --version $(TS_VERSION) \
	  $(CMD_OVER) $(WIFI_OVER) --from $(TOP)/etc/def --from $(UOBJ)/rec --from $(UOBJ)/rec/sys --user $(TOP)/etc/xtad \
	  $(addprefix --exclude ,$(SYS_VOL_EXCLUDE)) --keep 01a0d8c4-5481-7b92-9db3-0abc1d2e5481

$(SYSUP_TPK): $(SYS_SET_DEPS) $(SYSUP_BOOT_DEPS) $(USER_ELF)
	@rm -rf $(SYSUP_STAGE) && mkdir -p $(SYSUP_STAGE)
	@cp $(TOP)/etc/boot/config.txt $(SYSUP_STAGE)/config.txt
	@if [ "$(RP1_CONSOLE)" = 1 ] || [ "$(RP1_UART)" = 1 ]; then echo 'enable_rp1_uart=1' >> $(SYSUP_STAGE)/config.txt; fi
	@printf '%s\n' "$(X64_CMDLINE)" > $(SYSUP_STAGE)/cmdline.txt
	@echo 'TPK $@'
	@python3 $(TOP)/tools/mktpk.py $(SYS_SET_ARGS) $(SYSUP_BOOT) -o $@
	@rm -rf $(SYSUP_STAGE)

# システムの実身の一覧(設計書 11.8.1): システムのボリュームの「システム」のレコード1。システム登録の上書きが読む
SYS_MAN_DIR := $(OBJDIR)/sysman
SYS_MAN     := $(SYS_MAN_DIR)/01a0d8c4-5211-7c52-9e0a-3b61d27f4c85_1.bin
$(SYS_MAN): $(SYS_SET_DEPS)
	@python3 $(TOP)/tools/mktpk.py $(SYS_SET_ARGS) --manifest $(SYS_MAN_DIR) >/dev/null
$(SYS_VOL): $(SYS_MAN)

sysup: $(SYSUP_TPK)

# 配布用に圧縮した SD カード・ディスクのイメージ: $(OBJDIR)/TessronOS-<機種の名前>-$(TS_VERSION).zip。
# 中身は TessronOS-<機種の名前>-$(TS_VERSION).img の 1 つ($(SD_IMG) と同じ内容)。名前の規則は .tpk と同じ
SD_ZIP := $(OUTDIR)/TessronOS-$(SYSUP_NAME)-$(TS_VERSION).zip
$(SD_ZIP): $(SD_IMG)
	@echo 'ZIP $@'
	@rm -f $@
	@python3 -c "import sys,zipfile; z=zipfile.ZipFile(sys.argv[1],'w',zipfile.ZIP_DEFLATED,compresslevel=6); z.write(sys.argv[2],sys.argv[3]); z.close()" 		$@ $(SD_IMG) TessronOS-$(SYSUP_NAME)-$(TS_VERSION).img

sdzip: $(SD_ZIP)

.PHONY: sysup sdzip

# プロセスのアプリの出力先(UOBJ)は KTEST の有無で分かれないが、調査用の出力(DLOG)の指定は変わる。
# 前に作ったものと指定が違えば、アプリとそのライブラリを作り直す。DLOG を使わない mbed TLS と ssh は除く
APP_DLOG_STAMP := $(UOBJ)/dlog.stamp
$(shell mkdir -p $(UOBJ); [ -f $(APP_DLOG_STAMP) ] && [ "$$(cat $(APP_DLOG_STAMP))" = "$(DLOG_CFLAGS)" ] || echo "$(DLOG_CFLAGS)" > $(APP_DLOG_STAMP))
APP_DLOG_OBJS := $(filter-out $(UOBJ)/lib/tls/% $(UOBJ)/ssh/%,$(shell find $(UOBJ) -name '*.o' -o -name '*.elf'))
ifneq ($(APP_DLOG_OBJS),)
$(APP_DLOG_OBJS): $(APP_DLOG_STAMP)
endif

clean:
	rm -rf obj $(filter-out obj,$(OBJ_ROOT)) $(EXE_FILE).elf $(EXE_FILE).img $(EXE_FILE).map $(EXE_FILE).lst

-include $(DEPS)

# obclaude_data.S が取り込む文章(/etc/claude-code/CLAUDE.md)。.incbin は .d に載らない
$(OBJDIR)/peripheral_kernel/obj/obclaude_data.o: $(TOP)/etc/claude-code/CLAUDE.md
