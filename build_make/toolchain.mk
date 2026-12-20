#
# toolchain.mk — ツールチェーンの探索
#
#   Order: TS_TOOLCHAIN (a bin directory; TS_X64_TOOLCHAIN for x86_64) > PATH > ~/.local/xPacks
#   > /<target>-gcc (where the toolchain's package of TessronOS puts it, design 12.1.1).
#   ~/.local/xPacks/<target>-gcc links to the toolchain tools/toolchain/build_toolchain.sh made
#   (aarch64-none-elf and x86_64-elf: binutils 2.45.1, GCC 15.2.0, newlib 4.5.0, GDB 16.3).
#

XPACK_PREFIX ?= $(HOME)/.local/xPacks

# ARCH(makefile が TARGET から決める)ごとのコンパイラの名前の頭と QEMU
TC_PREFIX_aarch64  := aarch64-none-elf-
QEMU_SYS_aarch64   := qemu-system-aarch64
QEMU_XPACK_aarch64 := qemu-arm
# x86_64: the x86_64-elf GCC of tools/toolchain/build_toolchain.sh in ~/.local/xPacks. QEMU is
# the Windows build (QEMU_WIN_X64 of x64.mk)
TC_PREFIX_x86_64   := x86_64-elf-
QEMU_SYS_x86_64    := qemu-system-x86_64
QEMU_XPACK_x86_64  := qemu-x86_64
TC_PREFIX := $(TC_PREFIX_$(ARCH))
QEMU_SYS  := $(QEMU_SYS_$(ARCH))

# x86_64 の bin ディレクトリは TS_X64_TOOLCHAIN(tools/x64/env.sh)。TS_TOOLCHAIN は aarch64 のもの
ifeq ($(ARCH),x86_64)
  TC_BIN_DIR := $(TS_X64_TOOLCHAIN)
else
  TC_BIN_DIR := $(TS_TOOLCHAIN)
endif

ifneq ($(TC_BIN_DIR),)
  CROSS := $(TC_BIN_DIR)/$(TC_PREFIX)
else ifneq ($(shell command -v $(TC_PREFIX)gcc 2>/dev/null),)
  CROSS := $(TC_PREFIX)
else ifneq ($(wildcard $(XPACK_PREFIX)/$(TC_PREFIX)gcc/bin/$(TC_PREFIX)gcc),)
  CROSS := $(XPACK_PREFIX)/$(TC_PREFIX)gcc/bin/$(TC_PREFIX)
else ifneq ($(wildcard /$(TC_PREFIX)gcc/bin/$(TC_PREFIX)gcc),)
  CROSS := /$(TC_PREFIX)gcc/bin/$(TC_PREFIX)
else
  $(error $(TC_PREFIX)gcc not found: run tools/setup_wsl.sh and "source tools/env.sh" (x86_64: tools/toolchain/build_toolchain.sh fetch x86_64 gdb mingw and "source tools/x64/env.sh"))
endif

CC      := $(CROSS)gcc
AS      := $(CROSS)gcc
LD      := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
OBJDUMP := $(CROSS)objdump
SIZE    := $(CROSS)size
GDB     := $(CROSS)gdb

ifneq ($(shell command -v $(QEMU_SYS) 2>/dev/null),)
  QEMU ?= $(QEMU_SYS)
else
  QEMU ?= $(XPACK_PREFIX)/$(QEMU_XPACK_$(ARCH))/bin/$(QEMU_SYS)
endif
