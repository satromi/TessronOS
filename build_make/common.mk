#
# common.mk — 共通のコンパイルオプションとパターンルール(設計書 13.3)
#

TOP     := ..
# 出力の置き場(docs/design/12-development.md 12.2.1)。中間の生成物(オブジェクト、システムの
# ボリューム、利用者のプログラムとレコード)は、/mnt/c より読み書きの速い WSL の ext4 の OBJ_ROOT に、
# ビルドごと(TARGET と BUILD_ID)に分けて置く。Windows から使うもの(カードとディスクのイメージ、
# システムとアプリのパッケージ、x64 の ESP、試験用のディスク)は OUTDIR(build_make/obj/<マシン><BUILD_ID>/)
# に置く。OBJ_ROOT はソースツリーごとに分ける。名前はツリーのパスの / を _ にしたもので、WSL から見た
# Windows のドライブ(/mnt/<ドライブ>/)は除く(/mnt/c/home/TessronOS なら ~/tessronos-obj-ts/home_TessronOS)。
# TessronOS の上では HOME が本人の実身なので、その下に置かれる(/USERS/<名前>/src/TessronOS なら
# /USERS/<名前>/tessronos-obj-ts/USERS_<名前>_src_TessronOS、設計書 12.2.3)。
# OBJ_ROOT=obj では、中間の生成物も build_make/obj の下の前と同じ場所に置く
OBJ_TREE := $(shell printf '%s' '$(abspath $(TOP))' | sed -e 's,^/,,' -e 's,^mnt/[a-zA-Z]/,,' -e 's,/,_,g')
OBJ_ROOT ?= $(HOME)/tessronos-obj-ts/$(OBJ_TREE)
OBJNAME  := $(TARGET)$(if $(filter 1,$(KTEST)),_ktest)$(BUILD_ID)
OUTDIR   := obj/$(OBJNAME)
OBJDIR   := $(OBJ_ROOT)/$(OBJNAME)
# イメージとパッケージを書くスクリプト(mksd.py、mktpk.py)は置き場を作らないので、先に作っておく
$(shell mkdir -p $(OUTDIR))
INCPATH := -I$(TOP)/include -I$(TOP)/config -I$(TOP)/kernel/knlinc \
	-I$(TOP)/kernel -I$(TOP)/peripheral_kernel \
	-I$(TOP)/kernel/sysdepend/cpu/core/$(ARCH_CORE) -I$(OBJDIR) \
	-I$(TOP)/peripheral_kernel/network/lwip/src/include \
	-I$(TOP)/peripheral_kernel/libc/include \
	-I$(TOP)/peripheral_kernel/network/port/include \
	-I$(TOP)/outer_kernel/font/port \
	-I$(TOP)/outer_kernel/font/freetype/include

# 命令セットの基準(ARCH=aarch64)。Raspberry Pi 4 系の Cortex-A72 は ARMv8.0-A で、CRC32 の命令はあるが、
# LSE のアトミック命令(ldadd、cas など)も暗号拡張(AES、SHA)も持たない。そのターゲットだけ
# ARMv8.0-A に CRC32 を足したもので作り、ほかは ARMv8.2-A のまま(docs/design/03-platform.md 3.6)
# アトミック操作は、ARMv8.0-A では関数(libgcc の __aarch64_cas4_acq_rel など)を呼ぶ形が
# 既定になる。ライブラリを結ばない小物もあるので、排他ロードとストアの命令で直に作らせる
ifeq ($(ARCH),aarch64)
ifeq ($(TARGET),_RPI4_)
ARCH_MARCH := armv8-a+crc
ARCHFLAGS := -march=$(ARCH_MARCH) -mno-outline-atomics
else
ARCH_MARCH := armv8.2-a
ARCHFLAGS := -march=$(ARCH_MARCH)
endif
# カーネルは浮動小数点・SIMD のレジスタを使わず(-mgeneral-regs-only)、整列の検査に
# 頼らない(-mstrict-align)。アトミック操作は関数を呼ばず、命令で直に作らせる
ARCH_KFLAGS  := -mgeneral-regs-only -mstrict-align
ARCH_KFLAGS2 := -mno-outline-atomics
endif
# x86_64: 命令セットの基準は x86-64-v2(SSE4.2、POPCNT。AVX2 は実行時に選ぶ)。カーネルは
# 最上位の 2GB に置き(-mcmodel=kernel)、割込みが利用者のでないスタックの赤い領域を
# 壊さないよう -mno-red-zone、浮動小数点・SIMD のレジスタは使わない(-mgeneral-regs-only)
ifeq ($(ARCH),x86_64)
ARCH_MARCH := x86-64-v2
ARCHFLAGS := -march=$(ARCH_MARCH)
ARCH_KFLAGS  := -mgeneral-regs-only -mno-red-zone -mcmodel=kernel
ARCH_KFLAGS2 :=
endif

# 利用者のプログラムの旗とアーキテクチャ別の置き場。UARCH_NOFP は浮動小数点を使わない小物の、
# UARCH_FP は使うプログラムの旗。UARCH_DIR はアセンブラのソース(crt0.S など)のアーキテクチャ別の
# ディレクトリ(AArch64 は元の場所)、USER_LD_DIR はリンカスクリプトの置き場(etc/linker/<>)
ifeq ($(ARCH),x86_64)
UARCH_NOFP  := -mgeneral-regs-only
UARCH_FP    :=
UARCH_DIR   := x86_64/
USER_LD_DIR := x64
# newlib の x86_64-elf 版が系を呼ぶ名前を、プログラムの下回りの名前(_write など)へ渡す
UARCH_LIBC  := $(TOP)/lib/libts/x86_64/sysnames.S
else
UARCH_NOFP  := -mgeneral-regs-only -mstrict-align
UARCH_FP    := -mstrict-align
UARCH_DIR   :=
USER_LD_DIR := user
UARCH_LIBC  :=
endif

# 利用者のプログラムと実身のレコード、それらが結ぶライブラリの置き場。BUILD_ID ごとに分け、
# 同時に走る別のビルドと取り合わない。命令セットの基準が違うターゲットのものは混ぜない。
# UOUT は、そのうち Windows から取り出すもの(make pkg などのアプリのパッケージ)の置き場
ifeq ($(TARGET),_RPI4_)
UOBJ_SUB := /v80
else ifeq ($(ARCH),x86_64)
UOBJ_SUB := /x64
else
UOBJ_SUB :=
endif
ifeq ($(OBJ_ROOT),obj)
UOBJ_BASE := obj
else
UOBJ_BASE := $(OBJ_ROOT)/user$(if $(BUILD_ID),_$(BUILD_ID))
endif
UOBJ := $(UOBJ_BASE)$(UOBJ_SUB)
UOUT := obj$(UOBJ_SUB)

# ビルドの間で共有する、ホームの下の生成物(NetBSD のスタック、Mesa、ACPICA、OpenBSD の Wi-Fi の層、
# wpa_supplicant、コマンド、ファームウェア)。作り直す規則は SHARED_X で排他に、それを結ぶ規則は
# SHARED_S で共有にロックを取り、同時に走る別のビルドが作りかけのものを結ばないようにする
SHARED_LOCK ?= $(HOME)/.tessronos-shared.lock
SHARED_X := flock -x $(SHARED_LOCK)
SHARED_S := flock -s $(SHARED_LOCK)

# カーネルのタスクのスタックは小さく、下にガードページがないので、4096 バイトを超える
# フレームは警告にする(設計書 4.7.7)
CFLAGS_COMMON := $(ARCHFLAGS) $(ARCH_KFLAGS) \
	-ffreestanding -fno-builtin -fno-common -fno-pic -fno-stack-protector \
	-fno-omit-frame-pointer $(ARCH_KFLAGS2) \
	-std=gnu11 -Wall -Wextra -Wno-unused-parameter \
	-Werror=implicit-function-declaration -Werror=int-conversion \
	-Wframe-larger-than=4096 \
	-MMD -MP

# FreeType の構成。何を組み込むか(port/ftmodule.h)と、どの選択肢を落とすか
# (port/ftoption.h)。ライブラリ側と使う側で同じでなければ構造体の形が食い違う
# ので、全体に効かせる(設計書 16.6)
CFLAGS_COMMON += -DFT_CONFIG_OPTIONS_H='<ftoption.h>' \
	-DFT_CONFIG_MODULES_H='<ftmodule.h>'

ASFLAGS_COMMON := $(ARCHFLAGS) -x assembler-with-cpp -g3 -MMD -MP

LDFLAGS_COMMON := $(ARCHFLAGS) -nostdlib -nostartfiles -static \
	-Wl,--gc-sections -Wl,--build-id=none

ifeq ($(KTEST),1)
  CFLAGS_COMMON += -DUSE_KTEST=1
  # KTGROUP=kernel|fs|gui|net で一族だけ走らせる(既定は全部)
  ifneq ($(KTONLY),)
    CFLAGS_COMMON += -DKT_ONE='"$(KTONLY)"'
  endif
  # KT_RUMP_S=<秒> で、rump の群の負荷を掛ける時間を変える(既定は 20 秒)
  ifneq ($(KT_RUMP_S),)
    CFLAGS_COMMON += -DKT_RUMP_S=$(KT_RUMP_S)
  endif
  # KT_CHURN_N=<回数> で、プロセスやタスクを作っては終える試験の回数を変える(既定は 1000 回)
  ifneq ($(KT_CHURN_N),)
    CFLAGS_COMMON += -DKT_CHURN_N=$(KT_CHURN_N)
  endif
  ifneq ($(KTGROUP),)
    ifneq ($(KTGROUP),all)
      CFLAGS_COMMON += -DKT_ONLY_$(shell echo $(KTGROUP) | tr a-z A-Z)=1
    endif
  endif
endif

# make BROWSER=1 BROWSER_BLINK=1 で、ブラウザは Blink を結んだ版になる(設計書 17.19)。
# 試験はそれに合わせて Blink の頁の試験を走らせる
ifeq ($(BROWSER_BLINK),1)
  CFLAGS_COMMON += -DKT_BROWSER_BLINK=1
endif

# make KLOCKSTAT=1 で、カーネルのロックの取得・競合・待ち・保持を取った所ごとに
# 数える(設計書 8.6.2、include/ts/klstat.h)。試験は組ごとに数を出す
ifeq ($(KLOCKSTAT),1)
  CFLAGS_COMMON += -DCNF_KLOCK_STAT=1
endif

# make KLOCK=<0〜3> で、カーネルの排他の方式を替える(docs/design/04-kernel.md 4.3.3)。
# 0 は大きなカーネルロック(Arm の既定)、3 はスケジューラのロックと物ごとのロック(x64 の既定)、
# 1 と 2 はその間の区切り。make KLOCKCHECK=1 で、ロックの順番の検査を試験のビルドでなくても入れる
ifneq ($(KLOCK),)
  CFLAGS_COMMON += -DCNF_KLOCK_MODE=$(KLOCK)
  ASFLAGS_COMMON += -DCNF_KLOCK_MODE=$(KLOCK)
endif
ifeq ($(KLOCKCHECK),1)
  CFLAGS_COMMON += -DCNF_KLOCK_CHECK=1
endif

# make STKWATCH=1 で、走っていないタスクのスタックの戻り番地が書き換えられたら、
# ディスパッチャがそのタスクを走らせる前に見つけて止まる(設計書 4.7.6)
ifeq ($(STKWATCH),1)
  CFLAGS_COMMON += -DCNF_STK_WATCH=1
  ASFLAGS_COMMON += -DCNF_STK_WATCH=1
endif

# 試験のビルドでは、タスクのスタックを決まった値で埋め、どこまで使ったかを測る。UITEST の
# stkuse で、タスクごとの最も深い使用量をコンソールに出す(設計書 4.7.7)
ifneq ($(filter 1,$(KTEST) $(UITEST)),)
  CFLAGS_COMMON += -DCNF_STK_USAGE=1
endif

# make DESKTOP=1 で、試験ではなくデスクトップが立ち上がる版を作る
ifeq ($(DESKTOP),1)
  CFLAGS_COMMON += -DUSE_DESKTOP=1
  # make DESKTOP=1 UITEST=1: 二つ目のシリアルから画面を操作できる(tools/ui_run.py)
  ifeq ($(UITEST),1)
    CFLAGS_COMMON += -DUSE_UITEST=1 -DUSE_UT_SERIAL=1 -DOB_DENY_LOG=1
  endif
  # make DESKTOP=1 TESTAGENT=1: 同じ操作を TCP と TLS で受ける試験用の口(設計書 12.4.1)。
  # 試験用のイメージだけ。シリアルの口は UITEST=1 を併せたときだけ開く
  ifeq ($(TESTAGENT),1)
    CFLAGS_COMMON += -DUSE_TESTAGENT=1
    ifneq ($(UITEST),1)
      CFLAGS_COMMON += -DUSE_UITEST=1 -DOB_DENY_LOG=1
    endif
  endif
endif

# make OACVLOG=1 で、プロセスの呼出しが権限の不足(E_OACV)で断られるたびに、
# どのプロセスがどの実身に何を求めたかをコンソールに「!OACV!」で出す(設計書 8.7.4)。
# UITEST=1 では常に出す
ifeq ($(OACVLOG),1)
  CFLAGS_COMMON += -DOB_DENY_LOG=1
endif

# make DLOG=net,bt(分野をカンマで区切る)または DLOG=all で、調査用のコンソールの出力
# (include/ts/dlog.h の DLOG)を組み込む。普段のビルドでは組み込まず、コンソールには
# カーネルの異常だけを出す。試験は待つ行があるので、KTEST=1 と UITEST=1 では all にする
# (設計書 12.2.2)。遠隔操作の試験用のイメージ(TESTAGENT=1)も、試験が行を待つので all にする
ifneq ($(filter 1,$(KTEST) $(UITEST) $(TESTAGENT)),)
  DLOG ?= all
endif
dlog_comma := ,
ifneq ($(DLOG),)
  ifeq ($(DLOG),all)
    DLOG_CFLAGS := -DDLOG_ALL=1
  else
    DLOG_CFLAGS := $(foreach a,$(subst $(dlog_comma), ,$(DLOG)),-DDLOG_ON_$(shell echo $(a) | tr a-z A-Z)=1)
  endif
  # カーネルは CFLAGS_COMMON で、プロセスのアプリとライブラリ(APP_CFLAGS、MS_CFLAGS、
  # PSX_CFLAGS、TLS_CFLAGS など)は ARCHFLAGS から組み立てるので、両方に足す。
  # CFLAGS_COMMON はここより前に := で展開済みなので、二重にはならない
  CFLAGS_COMMON += $(DLOG_CFLAGS)
  ARCHFLAGS += $(DLOG_CFLAGS)
endif

# make LXTRACE=git,grep で、プログラムの名前(最後の名前)がそのどれかの Linux のプロセスの
# 呼出しを、引数と答えとともにコンソールに出す(strace の代わり。lx_main.c の knl_lx_traced)。
# 例外で止まったときのシグナルと場所も出す。調べるときだけ使う(設計書 12.2.2)
ifneq ($(LXTRACE),)
  CFLAGS_COMMON += -DLX_TRACE='"$(LXTRACE)"'
endif

# make PGCHECK=1 で、返したページに模様を書き、もう一度渡すときに確かめる。返した後に
# 書かれたページと、2 度返されたページを、コンソールに「pgcheck:」で出す(設計書 9.8.1)。
# 旗は全部の翻訳に効くので、BUILD_ID を分けて作る
ifeq ($(PGCHECK),1)
  CFLAGS_COMMON += -DPF_FREE_CHECK=1
endif

# make NETSTACK=netbsd(既定)で、TCP/IP スタックは NetBSD のもの(rump カーネルとして
# tools/netbsd/build.sh が作る一つのオブジェクト)。NETSTACK=lwip で以前の lwIP に戻す
# (設計書 12.6)。オブジェクトが無ければ、リンクの前に tools/netbsd/build.sh が作る
NETSTACK ?= netbsd
# 命令セットの基準ごとに別の置き場に作る(Raspberry Pi 4 系は ARMv8.0-A の版)。
# x64 は tools/x64/netbsd/build.sh が作る x86_64 の版
# make WG=1: WireGuard in the stack, its object and its sources apart from the others'
ifeq ($(WG),1)
  CFLAGS_COMMON += -DUSE_WG=1
  WG_SUFFIX := -wg
endif
ifeq ($(TARGET),_RPI4_)
NETBSD_OBJ ?= $(HOME)/tessronos-netbsd-v80$(WG_SUFFIX)/rumpnet.o
else ifeq ($(ARCH),x86_64)
NETBSD_OBJ ?= $(HOME)/tessronos-netbsd-x64$(WG_SUFFIX)/rumpnet.o
else
NETBSD_OBJ ?= $(HOME)/tessronos-netbsd$(WG_SUFFIX)/rumpnet.o
endif
ifeq ($(NETSTACK),netbsd)
  CFLAGS_COMMON += -DTS_NETSTACK_NETBSD=1
  EXTRA_OBJS += $(NETBSD_OBJ)
  # make RUTRACE=1: 待ちが数秒続いたロックを、待たせた場所と一緒に出す(rumpuser.c)
  ifeq ($(RUTRACE),1)
    CFLAGS_COMMON += -DRU_TRACE=1
  endif
else ifneq ($(NETSTACK),lwip)
  $(error unknown NETSTACK "$(NETSTACK)" (use netbsd or lwip))
endif

# make MOZC=1 で、かな漢字変換器 mozc(tools/mozc/build.sh で作る一つのオブジェクト)
# を組み込む。無ければ outer_kernel/kconv のローマ字かな変換だけで入力する
# Raspberry Pi 4 系は ARMv8.0-A で作ったもの(OUT=~/tessronos-mozc-v80 MARCH=armv8-a+crc)
ifeq ($(TARGET),_RPI4_)
MOZC_OBJ ?= $(HOME)/tessronos-mozc-v80/tsmozc.o
else ifeq ($(ARCH),x86_64)
# x64 は tools/x64/mozc/build.sh が作る x86_64 の版
MOZC_OBJ ?= $(HOME)/tessronos-mozc-x64/tsmozc.o
else
MOZC_OBJ ?= $(HOME)/tessronos-mozc/tsmozc.o
endif
ifeq ($(MOZC),1)
  CFLAGS_COMMON += -DUSE_MOZC=1
  EXTRA_OBJS += $(MOZC_OBJ)
endif

ifeq ($(DEBUG),1)
  CFLAGS_COMMON += -O0 -g3 -DCHK_LOCKORDER=1
else
  CFLAGS_COMMON += -O2 -g3
endif

# パターンルール: ソースは TOP からの相対パス、オブジェクトは obj/<TARGET>/ 以下に同じ階層で置く
$(OBJDIR)/%.o: $(TOP)/%.c
	@mkdir -p $(dir $@)
	@echo 'CC  $<'
	@$(CC) $(CFLAGS) $(INCPATH) -c -o $@ $<

$(OBJDIR)/%.o: $(TOP)/%.S
	@mkdir -p $(dir $@)
	@echo 'AS  $<'
	@$(AS) $(ASFLAGS) $(INCPATH) -c -o $@ $<

# 前の置き場の名前で頼まれた目的物(make obj/<マシン><BUILD_ID>/lib/libftp/ftp.o、make obj/docedit.elf
# など)は、今の置き場のものを作る
ifneq ($(OBJ_ROOT),obj)
$(OUTDIR)/%: $(OBJDIR)/% ;
$(UOUT)/%: $(UOBJ)/% ;
endif
