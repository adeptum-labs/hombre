# The Hombre Operating System.
# Copyright © 2026 Adam Waldenberg and Adeptum AB.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#
# Website: https://www.adeptum.se
# Contact: info@adeptum.se

# A failed recipe must not leave a half-written target behind.
.DELETE_ON_ERROR:

BUILD        := build
COMMIT_HEADER := $(BUILD)/build_commit.hpp
IMAGE        := $(BUILD)/hombre.img
IMAGE_NOKERN := $(BUILD)/hombre-nokernel.img
OVMF         := /usr/share/OVMF

# The drives make run attaches as virtio-blk disks: DISK is DF0:, the boot
# disk, and the optional DISK1, DISK2 and DISK3 are DF1: to DF3:; a drive
# without one is empty. Each may be any path, spaces and & included; DISK
# defaults to the generated test disk. They reach the recipes through the
# environment, so no character in them is shell syntax. Drive n sits in PCI
# slot 0x10 + n, which is how the kernel tells the drives apart.
TEST_DISK := $(BUILD)/test-disk.dms
TEST_DISK2 := $(BUILD)/test-disk2.dms
SLOW_DISK := $(BUILD)/slow-disk.dms
PIC_DISK  := $(BUILD)/pic-disk.adf
# The disk of the MultiView boot check: one picture larger than the screen.
MULTIVIEW_DISK := $(BUILD)/multiview-disk.adf
# The disk of the PNG and JPEG datatype boot check.
IMAGETYPES_DISK := $(BUILD)/imagedatatypes-disk.adf
# The files and the hard disk of the backdrop boot check.
BACKDROP_DIR  := $(BUILD)/backdrops
BACKDROPS_HDF := $(BUILD)/backdrops.hdf
# The icons and the hard disk of the PNG icon boot check.
PNGICONS_DIR := $(BUILD)/pngicons
PNGICONS_HDF := $(BUILD)/pngicons.hdf
PNGICONS_PPM := $(abspath $(BUILD))/pngicons.ppm
# The hard disks of the listtest boot checks, with the test disk's files and
# with a Workbench disk's.
LISTTEST_HDF      := $(BUILD)/listtest.hdf
LISTTEST_PICS_HDF := $(BUILD)/listtest-pics.hdf
LISTTEST_SHOTS    := $(abspath $(BUILD))/listtest
# The icons and the hard disk of the list view boot check.
LISTVIEW_DIR := $(BUILD)/listview
LISTVIEW_HDF := $(BUILD)/listview.hdf
LISTVIEW_PPM := $(abspath $(BUILD))/listview
# A hard disk image whose one partition, DH0:, holds the test disk's volume.
TEST_HDF  := $(BUILD)/test.hdf
# The old ENVARC: prefs files and hard disk of the saved-prefs boot check.
SAVED_PREFS_MONITOR  := $(BUILD)/saved-prefs-monitor.prefs
SAVED_PREFS_VOLUME   := $(BUILD)/saved-prefs-volume.prefs
SAVED_PREFS_HARDWARE := $(BUILD)/saved-prefs-hardware.prefs
SAVED_PREFS_HDF      := $(BUILD)/saved-prefs.hdf
# The hard disk of the maximum speed game runs: the maximum speed tick on.
MAX_SPEED_PREFS_HARDWARE := $(BUILD)/max-speed-prefs-hardware.prefs
MAX_SPEED_PREFS_HDF      := $(BUILD)/max-speed-prefs.hdf
# The same partition inside a GPT of a disk with 4096 byte sectors.
TEST_HDF4K := $(BUILD)/test-gpt4k.hdf
# A bootable hard disk whose DH0: holds the test disk as Disks/test.dms.
BROWSE_HDF := $(BUILD)/browse.hdf
# USB sticks as a PC formats them, one FAT32 and one FAT16, that hold the
# test disk in the root, the second test disk as games/test-disk2.dms and a
# text file the monitor's browser leaves out.
USB_STICK   := $(BUILD)/usb-stick.img
USB_STICK16 := $(BUILD)/usb-stick16.img
USB_NOTE    := $(BUILD)/usb-stick-readme.txt
ADFTOOL   := $(BUILD)/tools/adftool
# An empty floppy dos can write, for check-floppy-write.
BLANK_ADF := $(BUILD)/blank.adf
DISK      ?= $(TEST_DISK)
export DISK DISK1 DISK2 DISK3

# LH0, LZ12 and the like from the command line or the environment, as DISK
# and DISK1 are: the archives make run mounts at boot. Each may be any path,
# spaces and & included; they reach the recipes through the environment.
# Only LH or LZ and then digits count, as make_image.sh takes them: LHA, LH,
# LZX, LH0X and LZLH3 are no archive.
archive_digits = $(if $(1),$(if $(subst 0,,$(subst 1,,$(subst 2,,$(subst 3,,$(subst 4,,$(subst 5,,$(subst 6,,$(subst 7,,$(subst 8,,$(subst 9,,$(1))))))))))),,yes))
archive_num    = $(if $(filter LH%,$(1)),$(patsubst LH%,%,$(1)),$(patsubst LZ%,%,$(1)))
archive_var    = $(if $(call archive_digits,$(call archive_num,$(1))),$(1))
ARCHIVE_VARS  := $(sort $(foreach v,$(filter LH% LZ%,$(.VARIABLES)),\
                   $(if $(filter command environment,$(firstword $(origin $(v)))),$(call archive_var,$(v)))))
export $(ARCHIVE_VARS)
# The boot image with those archives under ARCHIVES/, made afresh for each
# run that has any: the files may have changed.
ARCHIVE_IMAGE := $(BUILD)/hombre-archives.img
BOOT_IMAGE    := $(if $(ARCHIVE_VARS),$(ARCHIVE_IMAGE),$(IMAGE))
DISK_IMG  := $(BUILD)/disk.img
# Extra disk images copied into the boot partition's root, space separated;
# each keeps its base name so the monitor lists it under BOOT:.
DISKS ?=
DISKS_STAMP := $(BUILD)/disks.stamp
DISK_STAMP  := $(BUILD)/disk.stamp

# Hard disk images make run attaches after the floppies: HDF and the
# optional HDF1 to HDF3, each an RDB-partitioned image or a bare DOS volume,
# whose partitions become DH0: and on. Hard disk n sits in PCI slot 0x18 + n.
# They are attached as they are and written to; HDF_SNAPSHOT=1 keeps every
# write in QEMU instead. HDF_BUS=ahci puts them on the q35 machine's SATA
# controller, HDF_BUS=ide on a PIIX3 IDE controller added in slot 0xb, HDF
# and HDF1 as master and slave of its primary channel and HDF2 and HDF3 of
# its secondary, and HDF_BUS=nvme on NVMe controllers instead of virtio-blk;
# HDF_SECTOR=4096 gives the NVMe disks 4096-byte sectors. With HDF given and
# DISK not, DF0: stays empty and Hombre boots from the hard disk.
export HDF HDF1 HDF2 HDF3 HDF_SNAPSHOT HDF_BUS HDF_SECTOR
ifneq ($(HDF),)
ifeq ($(origin DISK),file)
NO_DF0 := 1
endif
endif

# Drives for the negative boots: 1000 zero bytes, the test disk with one
# byte changed inside the packed data of its first track, and the second
# test disk whose DMS track 0 holds only the DMS!!ERR filler.
ZERO_DISK    := $(BUILD)/zero-disk.bin
CORRUPT_DISK := $(BUILD)/corrupt-disk.dms
NO_TRACK_ZERO_DISK := $(BUILD)/no-track-zero.dms

# The loader is a COFF object built by clang for the Windows target and
# linked into a PE32+ image by GNU ld, which is what UEFI firmware loads.
CXX      := clang++
LD       := ld.bfd
CXXFLAGS := -target x86_64-windows-gnu -ffreestanding -fno-exceptions -fno-rtti \
            -fshort-wchar -mno-red-zone -fno-stack-protector -std=c++20 \
            -Wall -Wextra -Werror -MMD -MP
LDFLAGS  := -m i386pep --subsystem 10 -e efi_main

LOADER_SRC := $(wildcard loader/*.cpp)
LOADER_OBJ := $(LOADER_SRC:%.cpp=$(BUILD)/%.o) $(BUILD)/loader/mem.o
LOADER     := $(BUILD)/BOOTX64.EFI

# The BIOS loader boots its own image, hombre-bios.img (make image-bios):
# stage 1 is the MBR's boot code and stage 2 a flat binary in the reserved
# sectors of the image's FAT32 partition. Their 16-bit parts are GNU
# assembler; stage 2's 32-bit core is C++ built by g++ for i386,
# freestanding, with its own 64-bit division helpers, as there is no 32-bit
# libgcc. min-pagesize=0 tells g++ that the BIOS data area and the other
# low addresses stage 2 reads are memory like any other.
BIOS_CXXFLAGS := -m32 -march=i686 -std=c++20 -Os -ffreestanding -fno-exceptions -fno-rtti \
                 --param=min-pagesize=0 \
                 -fno-threadsafe-statics -fno-stack-protector -fno-pic -fno-pie -mno-sse \
                 -mno-mmx -mno-80387 -fno-asynchronous-unwind-tables -nostdlib \
                 -Wall -Wextra -Werror -MMD -MP
BIOS_SRC   := $(wildcard bios/*.cpp)
BIOS_OBJ   := $(BUILD)/bios/stage2_entry.o $(BIOS_SRC:%.cpp=$(BUILD)/%.o) $(BUILD)/bios/mem.o
STAGE1     := $(BUILD)/bios/stage1.bin
STAGE2     := $(BUILD)/bios/stage2.bin
IMAGE_BIOS := $(BUILD)/hombre-bios.img
IMAGE_STICK := $(BUILD)/hombre-stick.img
# The CD image (make iso) holds both disk images; its BIOS side needs a
# stage 1 of its own.
STAGE1_CD := $(BUILD)/bios/stage1-cd.bin
IMAGE_ISO := $(BUILD)/hombre.iso
IMAGE_BIOS_NOKERN := $(BUILD)/hombre-bios-nokernel.img

# The kernel is an ELF64 executable built by g++ and linked at its physical
# load address mapped into the higher half (see kernel/linker.ld).
#
# KCXXEXTRA adds flags to the kernel build, its copy of common/ included,
# and is empty by default. The objects do not depend on it, so change it
# only after make clean. make clean && make KCXXEXTRA=-DHOMBRE_M68K_TRACE
# builds a kernel that logs every translated 68000 block, its guest pc and
# first four opcode words, on the serial console.
# KCXXEXTRA=-DHOMBRE_BOOPSI_TRACE logs BOOPSI methods: those C++ sends or
# dispatches, with their tag lists and results, and the ones 68000 code
# sends to 68000 dispatchers, seen as a block starting at a class's h_Entry
# (see common/libs/boopsi/boopsi_trace.hpp).
# KCXXEXTRA=-DHOMBRE_TRACE_POINTER logs, every 200 pointer moves, the time
# the moves took to draw and the time between mouse polls (see
# common/pointer_trace.hpp).
KCXXEXTRA ?=
KCXX      := g++
KLD       := ld.bfd
# Kernel code runs on stacks of 32 KiB (the interrupt stacks) and 64 KiB
# (the boot stack, the tasks), with no guard page under the boot stack: a
# function whose frame alone takes 24 KiB fails the build.
KSTACKFLAGS := -Wframe-larger-than=24576
KCXXFLAGS := -std=c++23 -O2 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-stack-protector \
             -fno-pic -fno-pie -mno-red-zone -mcmodel=kernel -mno-sse -mno-mmx -nostdlib \
             -ffunction-sections -fdata-sections \
             -Wall -Wextra -Werror $(KSTACKFLAGS) -MMD -MP -I$(BUILD) $(KCXXEXTRA)
# Each function and object in a section of its own, so the link drops what
# nothing calls or refers to: bodies emitted only for linkage, where every
# call was inlined, keeping the kernel small.
KLDFLAGS  := -nostdlib -T kernel/linker.ld -z max-page-size=0x1000 --gc-sections
# x86-64 patches run on their caller's stack in ring 0, where no FPU state
# is saved.
%/common/libs/exec/patch_native.o: KCXXFLAGS += -mgeneral-regs-only
# GCC caps the code inlining adds only in units above large-unit-insns. The
# libraries and the 68k runner, split over several sources, fall below it
# file by file, so the cap is applied to them as it was to their single
# sources, so the split does not grow the kernel. A file that joins one of
# their folders gets it too.
SPLIT_LIBS := exec dos intuition workbench graphics gadtools picture_dt
$(foreach l,$(SPLIT_LIBS),$(BUILD)/common/libs/$(l)/%.o): KCXXFLAGS += --param large-unit-insns=1
$(BUILD)/kernel/amiga/%.o: KCXXFLAGS += --param large-unit-insns=1
# The Wuffs C code is freestanding: its stdint.h and stdbool.h come from the
# compiler, while common/image/kernel/ supplies stdlib.h and string.h. The
# calloc and free it refers to get names of their own, so the kernel's
# stubs for them stay out of the way of anything else.
KCC          := gcc
KCFLAGS      := -std=c11 -O2 -ffreestanding -fno-pic -fno-pie -mno-red-zone \
                -mcmodel=kernel -mno-sse -mno-mmx -fno-stack-protector -Wall -Wextra \
                -nostdinc -isystem $(shell $(KCC) -print-file-name=include) \
                -isystem common/image/kernel -Dcalloc=image_wuffs_calloc \
                -Dfree=image_wuffs_free -MMD -MP
# The mem* routines are built with these: they keep the compiler from turning
# their loops back into calls to the very functions being defined.
KMEMFLAGS := -fno-builtin -fno-tree-loop-distribute-patterns

# The shared sources in common/, the native AmigaOS libraries in common/libs/,
# the shell in common/shell/, the 68k processor in common/m68k/ and the Amiga
# hardware in common/hardware/, other than the mem* routines, are built once
# for the kernel, into $(BUILD)/common/, and once for the host, into
# $(BUILD)/host/common/, where every test program and host tool links them.
COMMON_SRC  := $(filter-out common/mem.cpp,$(wildcard common/*.cpp common/libs/*.cpp \
                    common/libs/*/*.cpp common/libs/*/*/*.cpp common/shell/*.cpp common/m68k/*.cpp \
                    common/hardware/*.cpp common/gfx/g80/*.cpp common/net/*.cpp \
                    common/crypto/*.cpp common/devlink/*.cpp \
                    common/archive/*.cpp))
COMMON_KOBJ := $(COMMON_SRC:%.cpp=$(BUILD)/%.o)
COMMON_HOBJ := $(COMMON_SRC:%.cpp=$(BUILD)/host/%.o)

# The theme pictures and colours, and the constexpr headers built from them.
# EXTRA_THEMES names more folders of theme folders. mktheme runs when a file
# or a folder of the themes and skins changes, which is how an added or
# removed theme or picture shows, and when the list of theme folders
# changes: the list is kept in a file of the build folder, written only when
# it differs, so a build with another EXTRA_THEMES in the same folder makes
# the headers of its own set. mktheme writes a header only when the text
# changed, so a change that leaves a header alone rebuilds nothing; the
# objects that read a header find it in their -MMD dependencies and wait
# for the stamp through an order-only prerequisite.
EXTRA_THEMES    ?=
THEME_ROOTS     := themes $(EXTRA_THEMES)
THEME_STAMP     := $(BUILD)/themes.stamp
THEME_ROOTS_FILE := $(BUILD)/theme_roots.txt
THEME_HEADER    := $(BUILD)/chrome_themes.hpp
THEME_COLOURS   := $(BUILD)/theme_colours.hpp
THEME_LIST      := $(BUILD)/theme_list.hpp
THEME_NAMES     := $(BUILD)/theme_names.hpp
THEME_TOOLBAR   := $(BUILD)/toolbar_icons.hpp
THEME_HEADERS   := $(THEME_HEADER) $(THEME_COLOURS) $(THEME_LIST) $(THEME_NAMES) \
                   $(THEME_TOOLBAR)
THEME_DIRS      := skins themes $(EXTRA_THEMES) \
                   $(wildcard skins/*/) $(wildcard skins/*/toolbar/) \
                   $(foreach r,$(THEME_ROOTS),$(wildcard $(r)/*/))
THEME_INPUTS    := themes/defaults.json \
                   $(wildcard skins/*/skin.json skins/*/*.png skins/*/toolbar/*.png) \
                   $(foreach r,$(THEME_ROOTS),$(wildcard $(r)/*/theme.json $(r)/*/*.png))
MKTHEME         := python3 -I tools/mktheme.py $(foreach r,$(THEME_ROOTS),--themes $(r)) \
                   --out $(THEME_HEADER) --colours $(THEME_COLOURS) \
                   --list $(THEME_LIST) --names $(THEME_NAMES) --toolbar $(THEME_TOOLBAR)

.PHONY: theme-roots-force
theme-roots-force:

$(THEME_ROOTS_FILE): theme-roots-force
	@mkdir -p $(@D)
	@echo '$(THEME_ROOTS)' | cmp -s - $@ || echo '$(THEME_ROOTS)' > $@

$(THEME_STAMP): tools/mktheme.py common/libs/chrome_palette.hpp $(THEME_ROOTS_FILE) \
        $(THEME_INPUTS) $(THEME_DIRS)
	@mkdir -p $(@D)
	$(MKTHEME)
	@touch $@

# The headers are as new as the stamp, or newer. One that mktheme left alone
# keeps its time, and so rebuilds nothing. One that is gone is written again.
$(THEME_HEADERS) &: $(THEME_STAMP)
	@test -f $(THEME_HEADER) -a -f $(THEME_COLOURS) -a -f $(THEME_LIST) \
	    -a -f $(THEME_NAMES) -a -f $(THEME_TOOLBAR) || $(MKTHEME)

.PHONY: theme-check
theme-check:
	python3 -I tools/mktheme.py --check $(foreach r,$(THEME_ROOTS),--themes $(r))
	python3 -I tests/mktheme_test.py

# The PNG and JPEG decoder lives below common/image/, outside the COMMON_SRC
# glob. Its C parts build once per target; the kernel additionally gets the
# private C library stubs the third-party object needs.
WUFFS_C     := third_party/wuffs/release/c/wuffs-v0.4.c
IMAGE_KOBJ  := $(BUILD)/common/image/decode.o $(BUILD)/common/image/wuffs.o \
               $(BUILD)/common/image/wuffs_impl.o \
               $(BUILD)/common/image/kernel/stubs.o
IMAGE_HOBJ  := $(BUILD)/host/common/image/decode.o $(BUILD)/host/common/image/wuffs.o \
               $(BUILD)/host/common/image/wuffs_impl.o

# lwIP is a git submodule, built once per target. Its heap is the caller's:
# the stack gives it pages at start, so none of it lands in .bss.
LWIP_DIR      := third_party/lwip
LWIP_INCLUDES := -isystem $(LWIP_DIR)/src/include -isystem common/net/lwip
LWIP_SRC      := $(wildcard $(LWIP_DIR)/src/core/*.c $(LWIP_DIR)/src/core/ipv4/*.c) \
                 $(LWIP_DIR)/src/netif/ethernet.c
LWIP_KOBJ     := $(LWIP_SRC:%.c=$(BUILD)/%.o) $(BUILD)/common/net/lwip/kernel/libc.o
LWIP_HOBJ     := $(LWIP_SRC:%.c=$(BUILD)/host/%.o)
LWIP_KCFLAGS  := -std=c11 -Os -ffreestanding -fno-pic -fno-pie -mno-red-zone -mcmodel=kernel \
                 -mno-sse -mno-mmx -fno-stack-protector -Wall -Wextra -nostdinc \
                 -isystem $(shell $(KCC) -print-file-name=include) \
                 -isystem common/net/lwip/kernel $(LWIP_INCLUDES) -MMD -MP

# Monocypher, vendored unmodified, gives the dev link its X25519,
# ChaCha20-Poly1305 and BLAKE2b. It is freestanding C99 and builds once per
# target, warning-free.
MONO_DIR     := third_party/monocypher
MONO_KOBJ    := $(BUILD)/third_party/monocypher/monocypher.o
MONO_HOBJ    := $(BUILD)/host/third_party/monocypher/monocypher.o
MONO_KCFLAGS := -std=c11 -O2 -ffreestanding -fno-pic -fno-pie -mno-red-zone \
                -mcmodel=kernel -mno-sse -mno-mmx -fno-stack-protector -Wall -Wextra \
                -Werror -nostdinc -isystem $(shell $(KCC) -print-file-name=include) -MMD -MP

# lhasa's LHA decoders, vendored (see third_party/lhasa/SOURCE for the one
# change to its method table and the decoders left out). The kernel gets C library shims
# and a calloc and free of its own that draw from the archive arena; the
# host builds against the host C library.
LHASA_DIR     := third_party/lhasa/lib
LHASA_UNITS   := lha_decoder crc16 lh1_decoder lh5_decoder lh6_decoder lh7_decoder \
                 lhx_decoder lk7_decoder lz5_decoder lzs_decoder null_decoder
LHASA_SRC     := $(LHASA_UNITS:%=$(LHASA_DIR)/%.c)
LHASA_KOBJ    := $(LHASA_UNITS:%=$(BUILD)/$(LHASA_DIR)/%.o) $(BUILD)/common/archive/lhasa_glue.o
LHASA_HOBJ    := $(LHASA_UNITS:%=$(BUILD)/host/$(LHASA_DIR)/%.o) \
                 $(BUILD)/host/common/archive/lhasa_glue.o
LHASA_KCFLAGS := -std=c11 -O2 -ffreestanding -fno-pic -fno-pie -mno-red-zone \
                 -mcmodel=kernel -mno-sse -mno-mmx -fno-stack-protector -Wall -Wextra \
                 -nostdinc -isystem $(shell $(KCC) -print-file-name=include) \
                 -isystem common/archive/kernel -Dcalloc=archive_lhasa_calloc \
                 -Dfree=archive_lhasa_free -I$(LHASA_DIR) -Werror -MMD -MP

KERNEL_SRC := $(wildcard kernel/*.cpp kernel/amiga/*.cpp kernel/g80/*.cpp)
KERNEL_OBJ := $(KERNEL_SRC:%.cpp=$(BUILD)/%.o) $(BUILD)/kernel/mem.o $(COMMON_KOBJ)
KERNEL     := $(BUILD)/KERNEL.ELF

# Kernels that provoke a CPU fault on purpose, one per value of
# HOMBRE_FAULT_TEST. Each is built into its own directory.
FAULT_TESTS := 1 2 3 4 5 6

.PHONY: all image archive-image image-nokernel image-bios image-stick disk-image run check check-bios check-onecore check-sad-log check-smp \
        check-desktop check-warm check-floppy-write \
        check-mp check-idle check-wait-halts check-key-repeat check-copper check-view check-laced check-dualpf check-ucop check-ucop-full check-ucop-deep check-copperirq check-loflist check-fetch-slots check-pacing check-speedline check-livespeed check-sprites check-screens check-held-gadget check-direct-draw check-pal-display \
        check-smc check-cpu020 check-cpu040 check-ssp check-bcpl check-bcpl-disk \
        check-audio check-tracktest check-alerttest check-fastmem check-highmem check-private \
        check-avail \
        check-hardware check-sysinfo check-bsdsocket check-vram check-workbench \
        check-wbpattern \
        check-backdrops check-pngicons check-listview check-multiview check-datatypes check-image-datatypes check-save24 \
        check-copy check-archives check-archives-damage check-archives-monitor check-nexus7 check-toki check-archives-real check-nofastmem check-patch-selftest check-patching check-layers check-usb-storage check-usb-ehci \
        check-usb-browse check-usb-hotplug check-ide \
        test check-devlink-tool check-devlink check-devlink-saddisk check-devlink-input check-devlink-shot check-lowlevel \
        test-dms iso \
        test-m68k clean

.PHONY: FORCE
FORCE:

# The commit the kernel was built from. The header is written only when its
# text changes, so an unchanged tree rebuilds nothing.
$(COMMIT_HEADER): FORCE
	@set -e; \
	mkdir -p $(@D); \
	commit=unknown; \
	if command -v git >/dev/null 2>&1; then \
	    commit=$$(git rev-parse --short=12 HEAD 2>/dev/null) || commit=unknown; \
	    if [ "$$commit" != unknown ] && ! git diff --quiet HEAD -- 2>/dev/null; then \
	        commit="$$commit-dirty"; \
	    fi; \
	fi; \
	printf '#pragma once\n\nnamespace hombre {\n\ninline constexpr char kBuildCommit[] = "%s";\n\n}\n' \
	    "$$commit" > $@.new; \
	cmp -s $@.new $@ || mv $@.new $@; \
	rm -f $@.new

# Holds the value DISKS had when the images were built, so a change to it
# rebuilds them.
$(DISKS_STAMP): FORCE
	@mkdir -p $(@D)
	@printf '%s\n' '$(DISKS)' | cmp -s - $@ || printf '%s\n' '$(DISKS)' > $@

# Holds the path, time and size of DISK, so the hard disks made from it are
# made again from another one. As a file name in a rule, a path with a space
# would be two.
$(DISK_STAMP): FORCE
	@mkdir -p $(@D)
	@now="$$DISK $$(stat -L -c '%Y %s' -- "$$DISK")"; \
	printf '%s\n' "$$now" | cmp -s - $@ || printf '%s\n' "$$now" > $@

all: image

image: $(IMAGE)

image-nokernel: $(IMAGE_NOKERN)

$(filter-out %/mem.o,$(LOADER_OBJ)): $(BUILD)/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(filter-out %/mem.o,$(BIOS_SRC:%.cpp=$(BUILD)/%.o)): $(BUILD)/%.o: %.cpp
	@mkdir -p $(@D)
	$(KCXX) $(BIOS_CXXFLAGS) -c $< -o $@

$(BUILD)/bios/%.o: bios/%.S bios/layout.h
	@mkdir -p $(@D)
	$(KCXX) -m32 -c $< -o $@

$(BUILD)/bios/mem.o: common/mem.cpp
	@mkdir -p $(@D)
	$(KCXX) $(BIOS_CXXFLAGS) $(KMEMFLAGS) -c $< -o $@

$(filter-out %/mem.o,$(KERNEL_OBJ)): $(BUILD)/%.o: %.cpp | $(THEME_STAMP) $(COMMIT_HEADER)
	@mkdir -p $(@D)
	$(KCXX) $(KCXXFLAGS) -c $< -o $@

# The splash image is read with .incbin, a dependency make cannot see.
$(BUILD)/kernel/splash.o: assets/splash.rle

# So are the ROM fonts, by the kernel and by the host programs.
$(BUILD)/common/libs/rom_fonts.o $(BUILD)/host/common/libs/rom_fonts.o: \
    assets/fonts/hasklig/hasklig.romfont

# The mem* routines are built once per target, without builtins (see
# KMEMFLAGS for the kernel).
$(BUILD)/loader/mem.o: common/mem.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -fno-builtin -c $< -o $@

$(BUILD)/kernel/mem.o: common/mem.cpp
	@mkdir -p $(@D)
	$(KCXX) $(KCXXFLAGS) $(KMEMFLAGS) -c $< -o $@

# PNG and JPEG decoding. decode.cpp and the Wuffs wrapper build for both
# targets; wuffs_impl.c, which compiles the third-party code, does not get
# -Werror, while the wrapper and the kernel stubs do.
$(BUILD)/common/image/decode.o: common/image/decode.cpp common/image/decode.hpp \
                                common/image/wuffs_wrap.h common/types.hpp
	@mkdir -p $(@D)
	$(KCXX) $(KCXXFLAGS) -c $< -o $@

$(BUILD)/host/common/image/decode.o: common/image/decode.cpp common/image/decode.hpp \
                                     common/image/wuffs_wrap.h common/types.hpp
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) -c $< -o $@

$(BUILD)/common/image/wuffs.o: common/image/wuffs.c common/image/wuffs_config.h \
                               common/image/wuffs_wrap.h common/image/wuffs_state.h \
                               $(WUFFS_C)
	@mkdir -p $(@D)
	$(KCC) $(KCFLAGS) -Werror -c $< -o $@

$(BUILD)/host/common/image/wuffs.o: common/image/wuffs.c common/image/wuffs_config.h \
                                    common/image/wuffs_wrap.h common/image/wuffs_state.h \
                                    $(WUFFS_C)
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -c $< -o $@

$(BUILD)/common/image/kernel/stubs.o: common/image/kernel/stubs.c \
                                      common/image/kernel/stdlib.h
	@mkdir -p $(@D)
	$(KCC) $(KCFLAGS) -Werror -c $< -o $@

$(BUILD)/common/image/wuffs_impl.o: common/image/wuffs_impl.c common/image/wuffs_config.h \
                                    common/image/wuffs_state.h $(WUFFS_C)
	@mkdir -p $(@D)
	$(KCC) $(KCFLAGS) -c $< -o $@

$(BUILD)/host/common/image/wuffs_impl.o: common/image/wuffs_impl.c \
                                         common/image/wuffs_config.h \
                                         common/image/wuffs_state.h $(WUFFS_C)
	@mkdir -p $(@D)
	$(HOSTCC) $(filter-out -Werror,$(HOSTCFLAGS)) -c $< -o $@

# Wuffs comes in as a git submodule; a clone made without it has none.
$(WUFFS_C):
	@echo "missing $@: run git submodule update --init" >&2
	@exit 1

# lwIP's own C is third-party and builds without -Werror; the libc stubs are
# ours and keep it. -fno-builtin keeps their loops from calling themselves.
$(BUILD)/third_party/lwip/%.o: third_party/lwip/%.c common/net/lwip/lwipopts.h \
                               common/net/lwip/arch/cc.h $(LWIP_DIR)/src/include/lwip/init.h
	@mkdir -p $(@D)
	$(KCC) $(LWIP_KCFLAGS) -c $< -o $@

$(BUILD)/host/third_party/lwip/%.o: third_party/lwip/%.c common/net/lwip/lwipopts.h \
                                    common/net/lwip/arch/cc.h $(LWIP_DIR)/src/include/lwip/init.h
	@mkdir -p $(@D)
	$(HOSTCC) $(filter-out -Werror,$(HOSTCFLAGS)) $(LWIP_INCLUDES) -c $< -o $@

$(BUILD)/common/net/lwip/kernel/libc.o: common/net/lwip/kernel/libc.c \
        common/net/lwip/kernel/string.h common/net/lwip/kernel/stdlib.h \
        $(LWIP_DIR)/src/include/lwip/init.h
	@mkdir -p $(@D)
	$(KCC) $(LWIP_KCFLAGS) $(KMEMFLAGS) -Werror -c $< -o $@

# lwIP comes in as a git submodule; a clone made without it has none.
$(LWIP_DIR)/src/include/lwip/init.h:
	@echo "missing $@: run git submodule update --init" >&2
	@exit 1

$(MONO_KOBJ): $(MONO_DIR)/monocypher.c $(MONO_DIR)/monocypher.h
	@mkdir -p $(@D)
	$(KCC) $(MONO_KCFLAGS) -c $< -o $@

$(MONO_HOBJ): $(MONO_DIR)/monocypher.c $(MONO_DIR)/monocypher.h
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -c $< -o $@

$(BUILD)/$(LHASA_DIR)/%.o: $(LHASA_DIR)/%.c
	@mkdir -p $(@D)
	$(KCC) $(LHASA_KCFLAGS) -c $< -o $@

$(BUILD)/host/$(LHASA_DIR)/%.o: $(LHASA_DIR)/%.c
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -I$(LHASA_DIR) -c $< -o $@

$(BUILD)/common/archive/lhasa_glue.o: common/archive/lhasa_glue.c
	@mkdir -p $(@D)
	$(KCC) $(LHASA_KCFLAGS) -c $< -o $@

$(BUILD)/host/common/archive/lhasa_glue.o: common/archive/lhasa_glue.c
	@mkdir -p $(@D)
	$(HOSTCC) $(HOSTCFLAGS) -I$(LHASA_DIR) -c $< -o $@

$(LOADER): $(LOADER_OBJ)
	$(LD) $(LDFLAGS) $^ -o $@

$(KERNEL): $(KERNEL_OBJ) $(IMAGE_KOBJ) $(LWIP_KOBJ) $(MONO_KOBJ) $(LHASA_KOBJ) kernel/linker.ld
	$(KLD) $(KLDFLAGS) $(KERNEL_OBJ) $(IMAGE_KOBJ) $(LWIP_KOBJ) $(MONO_KOBJ) $(LHASA_KOBJ) -o $@

# The WiFi firmware is Intel's, shipped unmodified beside its licence.
FIRMWARE_DIR := firmware/intel
FIRMWARE_OK  := $(BUILD)/firmware.ok

FIRMWARE_FILES := $(addprefix $(FIRMWARE_DIR)/,$(shell awk '{print $$2}' \
                    $(FIRMWARE_DIR)/SHA256SUMS))

$(FIRMWARE_OK): $(FIRMWARE_FILES) $(FIRMWARE_DIR)/SHA256SUMS \
                third_party/openbsd/NOTICE.iwx
	cd $(FIRMWARE_DIR) && sha256sum -c --quiet SHA256SUMS
	@mkdir -p $(@D)
	@touch $@

$(IMAGE): $(LOADER) $(KERNEL) tools/make_image.sh $(DISKS_STAMP) $(FIRMWARE_OK)
	tools/make_image.sh --firmware $(FIRMWARE_DIR) $@ $(LOADER) $(KERNEL) $(DISKS)

archive-image: $(if $(ARCHIVE_VARS),$(ARCHIVE_IMAGE))
$(ARCHIVE_IMAGE): $(LOADER) $(KERNEL) tools/make_image.sh $(DISKS_STAMP) $(FIRMWARE_OK) FORCE
	set --; for v in $(ARCHIVE_VARS); do eval "src=\$$$$v"; set -- "$$@" --archive "$$v" "$$src"; done; \
	tools/make_image.sh --firmware $(FIRMWARE_DIR) "$$@" $@ $(LOADER) $(KERNEL) $(DISKS)

# A boot stick with the empty floppy in its root, a boot file.
FLOPPY_IMAGE := $(BUILD)/hombre-floppy.img
$(FLOPPY_IMAGE): $(LOADER) $(KERNEL) tools/make_image.sh $(BLANK_ADF) $(FIRMWARE_OK)
	tools/make_image.sh --firmware $(FIRMWARE_DIR) $@ $(LOADER) $(KERNEL) $(BLANK_ADF)

$(STAGE1): $(BUILD)/bios/stage1.o
	$(KLD) -m elf_i386 -Ttext=0x7C00 -e start --oformat binary $< -o $@

$(BUILD)/bios/stage2.elf: $(BIOS_OBJ) bios/linker.ld
	$(KLD) -m elf_i386 -nostdlib --no-warn-rwx-segments -T bios/linker.ld $(BIOS_OBJ) -o $@

$(STAGE2): $(BUILD)/bios/stage2.elf
	objcopy -O binary $< $@

image-bios: $(IMAGE_BIOS)
image-stick: $(IMAGE_STICK)

$(BUILD)/bios/stage1-cd.o: bios/stage1.S bios/layout.h
	@mkdir -p $(@D)
	$(KCXX) -m32 -DSTAGE1_CHS -c $< -o $@

$(STAGE1_CD): $(BUILD)/bios/stage1-cd.o
	$(KLD) -m elf_i386 -Ttext=0x7C00 -e start --oformat binary $< -o $@

iso: $(IMAGE_ISO)

$(IMAGE_ISO): $(IMAGE_BIOS) $(STAGE1_CD) $(IMAGE) tools/make_iso.sh
	tools/make_iso.sh $@ $(IMAGE_BIOS) $(STAGE1_CD) $(IMAGE)

$(IMAGE_BIOS): $(STAGE1) $(STAGE2) $(KERNEL) tools/make_bios_image.sh $(DISKS_STAMP) \
               $(FIRMWARE_OK)
	tools/make_bios_image.sh --firmware $(FIRMWARE_DIR) $@ $(STAGE1) $(STAGE2) \
		$(KERNEL) $(DISKS)

$(IMAGE_STICK): $(STAGE1) $(STAGE2) $(LOADER) $(KERNEL) tools/make_bios_image.sh \
                $(DISKS_STAMP) $(FIRMWARE_OK)
	tools/make_bios_image.sh --firmware $(FIRMWARE_DIR) --efi $(LOADER) $@ \
		$(STAGE1) $(STAGE2) $(KERNEL) $(DISKS)

# Both test disks as boot files, for the restart checks.
WARM_IMAGE      := $(BUILD)/hombre-warm.img
WARM_IMAGE_BIOS := $(BUILD)/hombre-warm-bios.img

$(WARM_IMAGE): $(LOADER) $(KERNEL) tools/make_image.sh $(TEST_DISK) $(TEST_DISK2) \
               $(FIRMWARE_OK)
	tools/make_image.sh --firmware $(FIRMWARE_DIR) $@ $(LOADER) $(KERNEL) \
		$(TEST_DISK) $(TEST_DISK2)

$(WARM_IMAGE_BIOS): $(STAGE1) $(STAGE2) $(KERNEL) tools/make_bios_image.sh $(TEST_DISK) \
                    $(TEST_DISK2) $(FIRMWARE_OK)
	tools/make_bios_image.sh --firmware $(FIRMWARE_DIR) $@ $(STAGE1) $(STAGE2) \
		$(KERNEL) $(TEST_DISK) $(TEST_DISK2)

$(IMAGE_BIOS_NOKERN): $(STAGE1) $(STAGE2) tools/make_bios_image.sh
	tools/make_bios_image.sh $@ $(STAGE1) $(STAGE2)

# Same disk without KERNEL.ELF, to exercise the loader's missing-file path.
$(IMAGE_NOKERN): $(LOADER) tools/make_image.sh
	tools/make_image.sh $@ $(LOADER)

# One fault-test image from the normal loader and a kernel built with
# -DHOMBRE_FAULT_TEST=<n> into build/fault<n>/. Called with the value n.
define FAULT_VARIANT
FAULT$(1)_DIR := $(BUILD)/fault$(1)
FAULT$(1)_OBJ := $(KERNEL_SRC:%.cpp=$$(FAULT$(1)_DIR)/%.o) $$(FAULT$(1)_DIR)/kernel/mem.o \
                 $$(COMMON_KOBJ)

.PHONY: image-fault$(1)
image-fault$(1): $(BUILD)/hombre-fault$(1).img

$$(filter-out %/mem.o $$(COMMON_KOBJ),$$(FAULT$(1)_OBJ)): $$(FAULT$(1)_DIR)/%.o: %.cpp \
        | $$(THEME_STAMP) $(COMMIT_HEADER)
	@mkdir -p $$(@D)
	$$(KCXX) $$(KCXXFLAGS) -DHOMBRE_FAULT_TEST=$(1) -c $$< -o $$@

$$(FAULT$(1)_DIR)/kernel/splash.o: assets/splash.rle

$$(FAULT$(1)_DIR)/kernel/mem.o: common/mem.cpp
	@mkdir -p $$(@D)
	$$(KCXX) $$(KCXXFLAGS) $$(KMEMFLAGS) -c $$< -o $$@

$$(FAULT$(1)_DIR)/KERNEL.ELF: $$(FAULT$(1)_OBJ) $$(IMAGE_KOBJ) $$(LWIP_KOBJ) $$(MONO_KOBJ) $$(LHASA_KOBJ) \
        kernel/linker.ld
	$$(KLD) $$(KLDFLAGS) $$(FAULT$(1)_OBJ) $$(IMAGE_KOBJ) $$(LWIP_KOBJ) $$(MONO_KOBJ) $$(LHASA_KOBJ) -o $$@

$(BUILD)/hombre-fault$(1).img: $$(LOADER) $$(FAULT$(1)_DIR)/KERNEL.ELF tools/make_image.sh \
        $$(FIRMWARE_OK)
	tools/make_image.sh --firmware $$(FIRMWARE_DIR) $$@ $$(LOADER) \
		$$(FAULT$(1)_DIR)/KERNEL.ELF

-include $$(FAULT$(1)_OBJ:.o=.d)
endef

$(foreach n,$(FAULT_TESTS),$(eval $(call FAULT_VARIANT,$(n))))

# A kernel built with one more define into build/<name>/, and its image
# build/hombre-<name>.img. Called with the name and the define.
define KERNEL_VARIANT
$(1)_DIR := $(BUILD)/$(1)
$(1)_OBJ := $(KERNEL_SRC:%.cpp=$$($(1)_DIR)/%.o) $$($(1)_DIR)/kernel/mem.o $$(COMMON_KOBJ)

.PHONY: image-$(1)
image-$(1): $(BUILD)/hombre-$(1).img

$$(filter-out %/mem.o $$(COMMON_KOBJ),$$($(1)_OBJ)): $$($(1)_DIR)/%.o: %.cpp \
        | $$(THEME_STAMP) $(COMMIT_HEADER)
	@mkdir -p $$(@D)
	$$(KCXX) $$(KCXXFLAGS) -D$(2) -c $$< -o $$@

$$($(1)_DIR)/kernel/splash.o: assets/splash.rle

$$($(1)_DIR)/kernel/mem.o: common/mem.cpp
	@mkdir -p $$(@D)
	$$(KCXX) $$(KCXXFLAGS) $$(KMEMFLAGS) -c $$< -o $$@

$$($(1)_DIR)/KERNEL.ELF: $$($(1)_OBJ) $$(IMAGE_KOBJ) $$(LWIP_KOBJ) $$(MONO_KOBJ) $$(LHASA_KOBJ) kernel/linker.ld
	$$(KLD) $$(KLDFLAGS) $$($(1)_OBJ) $$(IMAGE_KOBJ) $$(LWIP_KOBJ) $$(MONO_KOBJ) $$(LHASA_KOBJ) -o $$@

$(BUILD)/hombre-$(1).img: $$(LOADER) $$($(1)_DIR)/KERNEL.ELF tools/make_image.sh $$(FIRMWARE_OK)
	tools/make_image.sh --firmware $$(FIRMWARE_DIR) $$@ $$(LOADER) $$($(1)_DIR)/KERNEL.ELF

.PHONY: image-$(1)-bios
image-$(1)-bios: $(BUILD)/hombre-$(1)-bios.img

$(BUILD)/hombre-$(1)-bios.img: $$(STAGE1) $$(STAGE2) $$($(1)_DIR)/KERNEL.ELF \
        tools/make_bios_image.sh $$(DISKS_STAMP) $$(FIRMWARE_OK)
	tools/make_bios_image.sh --firmware $$(FIRMWARE_DIR) $$@ $$(STAGE1) $$(STAGE2) \
		$$($(1)_DIR)/KERNEL.ELF $$(DISKS)

-include $$($(1)_OBJ:.o=.d)
endef

# wifisim: the WiFi station against simulated access points, carried over
# QEMU's virtio network card. iwntrace: the Intel 4965 driver logs each step.
$(eval $(call KERNEL_VARIANT,wifisim,HOMBRE_WIFI_SIM))
$(eval $(call KERNEL_VARIANT,iwntrace,HOMBRE_IWN_TRACE))
# A kernel 4 MiB larger in memory, which check-devlink starts over the link.
$(eval $(call KERNEL_VARIANT,ballast,HOMBRE_DEVLINK_BALLAST))

# -pdpe1gb: with 1 GiB pages exposed, KVM on this host fails with an internal
# error while the firmware is still in 32-bit mode.
# The boot image opens as a snapshot and the firmware variables are run's
# own, so a boot check can run beside it.
# The machine gets a virtio network card on QEMU's user-mode network, in
# place of the card it would otherwise have.
# AUDIODEV is QEMU's sound backend for the HD Audio controller: pa
# (PulseAudio and PipeWire), alsa, sdl, or none for silence.
AUDIODEV ?= pa
# SMP is the number of processors run gives the machine.
SMP ?= 4
# RES is the size of the display run gives the machine: its VGA adapter names
# it as the monitor's preferred size, which OVMF and the BIOS loader take.
# 640x512 shows a PAL screen at exactly its own size and an NTSC one (640x400)
# the same with bars above and below; zoom the QEMU window to enlarge it.
# RES=1280x1024 gives a window twice that size, RES=1280x800 is the size the
# boot checks run at; RES= alone leaves the firmware's own.
RES ?= 640x512
# CORES is the number of processors make check and the disk checks give the
# machine: 4, as a PC has several, or another number, as in make check CORES=1.
# Boots that name a number of their own keep it, so the one-processor boots of
# check-onecore stay on one whatever CORES says.
CORES ?= 4
BOOT_CHECK := tools/boot_check.sh $(if $(CORES),--smp $(CORES))
# Fails a check of the user's own disk before it boots, naming what the disk
# lacks. After it come the variable with the disk's path, the disk needed and
# the files the check uses.
CHECK_DISK := @ADFTOOL=$(ADFTOOL) tools/check_disk.sh
WB31_DISK  := "a Workbench 3.1 disk, a .dms or .adf"
WB1_DISK   := "a Workbench 1.3 or 1.4 disk, a .dms or .adf"

run: image disk-image archive-image
	cp $(OVMF)/OVMF_VARS_4M.fd $(BUILD)/OVMF_VARS-run.fd
	extra=; \
	if [ -z "$(NO_DF0)" ]; then \
	    extra="-drive if=none,id=disk0,format=raw,readonly=on,file=$(DISK_IMG)"; \
	    extra="$$extra -device virtio-blk-pci,disable-legacy=on,drive=disk0,addr=0x10"; \
	fi; \
	for n in 1 2 3; do \
	    if [ -f $(BUILD)/disk$$n.img ]; then \
	        extra="$$extra -drive if=none,id=disk$$n,format=raw,readonly=on,file=$(BUILD)/disk$$n.img"; \
	        extra="$$extra -device virtio-blk-pci,disable-legacy=on,drive=disk$$n,addr=0x1$$n"; \
	    fi; \
	done; \
	vga=; if [ -n "$(RES)" ]; then \
	    case "$(RES)" in [1-9]*x[1-9]*) ;; *) echo "RES must be <width>x<height>" >&2; exit 1 ;; esac; \
	    res="$(RES)"; vga="-vga none -device VGA,addr=0x1,xres=$${res%x*},yres=$${res#*x}"; \
	fi; \
	snap=; if [ -n "$$HDF_SNAPSHOT" ]; then snap=",snapshot=on"; fi; \
	set --; n=0; \
	[ "$$HDF_BUS" != ide ] || set -- -device piix3-ide,id=pide,addr=0xb; \
	for f in "$$HDF" "$$HDF1" "$$HDF2" "$$HDF3"; do \
	    if [ -n "$$f" ]; then \
	        [ -f "$$f" ] || { echo "missing hard disk image $$f" >&2; exit 1; }; \
	        set -- "$$@" -drive "if=none,id=hd$$n,format=raw$$snap,file=$$(echo "$$f" | sed 's/,/,,/g')"; \
	        case "$$HDF_BUS" in \
	        ahci) set -- "$$@" -device ide-hd,drive=hd$$n,bus=ide.$$((n + 1)) ;; \
	        ide) set -- "$$@" -device ide-hd,drive=hd$$n,bus=pide.$$((n / 2)),unit=$$((n % 2)) ;; \
	        nvme) set -- "$$@" -device nvme,id=nvme$$n,serial=hombre$$n \
	                  -device nvme-ns,drive=hd$$n,bus=nvme$$n,logical_block_size=$${HDF_SECTOR:-512},physical_block_size=$${HDF_SECTOR:-512} ;; \
	        *) set -- "$$@" -device virtio-blk-pci,disable-legacy=on,drive=hd$$n,addr=$$(printf '0x%x' $$((24 + n))) ;; \
	        esac; \
	    fi; \
	    n=$$((n + 1)); \
	done; \
	qemu-system-x86_64 -enable-kvm -cpu host,-pdpe1gb -machine q35 -m 1G \
	    -smp $(SMP) $$vga -serial stdio \
	    -drive if=pflash,format=raw,readonly=on,file=$(OVMF)/OVMF_CODE_4M.fd \
	    -drive if=pflash,format=raw,file=$(BUILD)/OVMF_VARS-run.fd \
	    -drive format=raw,snapshot=on,file=$(BOOT_IMAGE) \
	    $$extra "$$@" \
	    -nic none -netdev user,id=net0 -device virtio-net-pci,disable-legacy=on,netdev=net0 \
	    -device qemu-xhci -device usb-kbd -device usb-mouse \
	    -audiodev $(AUDIODEV),id=snd0 -device ich9-intel-hda -device hda-output,audiodev=snd0

# The boots attach the generated test disk whatever DISK says, so they stay
# hermetic. The main boot expects its size in 512-byte sectors, rounded up.
# Monitor key sequences, each step given a moment: suspend the task listed
# after the shell, DevLink and Intuition and type a command while it is held, then
# resume and end it.
MONITOR_STEP    := mouse_move 0 0;mouse_move 0 0
# The pointer to the top left corner from wherever it is, then onto the
# monitor's close gadget, and a click.
MONITOR_CORNER  := mouse_move -120 -120;mouse_move -120 -120;mouse_move -120 -120;mouse_move -120 -120;mouse_move -120 -120;mouse_move -120 -120
MONITOR_CLOSE   := $(MONITOR_CORNER);mouse_move 19 17;mouse_button 1;mouse_button 0;$(MONITOR_STEP)
F_KEYS          := sendkey f1;sendkey f2;sendkey f3;sendkey f4;sendkey f5;sendkey f6;sendkey f7;sendkey f8;sendkey f9;sendkey f10
MOUSE_CLICK     := mouse_move 20 20;mouse_move 20 20;mouse_button 1;mouse_button 0
TYPE_VERSION    := sendkey v;sendkey e;sendkey r;sendkey s;sendkey i;sendkey o;sendkey n;sendkey ret
# Six screendumps of splittest's display, a quarter of a second apart: in
# each, every line of a copper interrupt shows the colour it had before
# the handler changed it, as the chips show it.
SPLIT_SHOTS     := $(BUILD)/splittest
SPLIT_RUN       := screendump $(SPLIT_SHOTS)-1.ppm;screendump $(SPLIT_SHOTS)-2.ppm;screendump $(SPLIT_SHOTS)-3.ppm;screendump $(SPLIT_SHOTS)-4.ppm;screendump $(SPLIT_SHOTS)-5.ppm;screendump $(SPLIT_SHOTS)-6.ppm
MONITOR_SELECT  := sendkey f12;$(MONITOR_STEP);sendkey down;$(MONITOR_STEP);sendkey down;$(MONITOR_STEP);sendkey down;$(MONITOR_STEP)
MONITOR_SUSPEND := $(MONITOR_SELECT);sendkey s;$(MONITOR_STEP);sendkey y;$(MONITOR_STEP);sendkey f12;$(MONITOR_STEP);$(TYPE_VERSION);$(MONITOR_STEP)
MONITOR_END     := $(MONITOR_SELECT);sendkey s;$(MONITOR_STEP);sendkey k;$(MONITOR_STEP);sendkey y;$(MONITOR_STEP);sendkey f12;$(MONITOR_STEP)
TYPE_CRASHTEST  := sendkey c;sendkey r;sendkey a;sendkey s;sendkey h;sendkey t;sendkey e;sendkey s;sendkey t;sendkey ret
TYPE_TIMER      := sendkey c;sendkey r;sendkey a;sendkey s;sendkey h;sendkey t;sendkey e;sendkey s;sendkey t;sendkey spc;sendkey t;sendkey ret
WAIT_4S         := $(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_STEP)
TYPE_ENDTEST    := sendkey e;sendkey x;sendkey e;sendkey c;sendkey u;sendkey t;sendkey e;sendkey spc;sendkey s;sendkey shift-dot;sendkey e;sendkey n;sendkey d;sendkey t;sendkey e;sendkey s;sendkey t;sendkey ret
MONITOR_KILL    := $(MONITOR_SELECT);sendkey k;$(MONITOR_STEP);sendkey y;$(MONITOR_STEP);sendkey f12;$(MONITOR_STEP)

# The groups of boot checks, each a target of its own. They run one after
# another, as every boot writes the same serial log.
CHECK_GROUPS := check-boot check-disks check-shell check-monitor \
    check-tasks check-input check-chips check-loadwb
.PHONY: $(CHECK_GROUPS)

check: image image-nokernel $(FAULT_TESTS:%=image-fault%) $(TEST_DISK) $(TEST_HDF) $(TEST_HDF4K) $(BROWSE_HDF) $(ADFTOOL) $(ZERO_DISK) $(CORRUPT_DISK) $(NO_TRACK_ZERO_DISK) check-floppy-write
	for group in $(CHECK_GROUPS); do \
	    $(MAKE) --no-print-directory $$group || exit 1; \
	done
	$(MAKE) --no-print-directory check-audio
	$(MAKE) --no-print-directory check-bcpl
	$(MAKE) --no-print-directory check-tracktest
	$(MAKE) --no-print-directory check-alerttest
	$(MAKE) --no-print-directory check-fastmem
	$(MAKE) --no-print-directory check-highmem
	$(MAKE) --no-print-directory check-private
	$(MAKE) --no-print-directory check-avail
	$(MAKE) --no-print-directory check-direct-draw
	$(MAKE) --no-print-directory check-pal-display
	$(MAKE) --no-print-directory check-ucop
	$(MAKE) --no-print-directory check-ucop-full
	$(MAKE) --no-print-directory check-ucop-deep
	$(MAKE) --no-print-directory check-failsafe
	$(MAKE) --no-print-directory check-onecore
	$(MAKE) --no-print-directory check-sad-log
	$(MAKE) --no-print-directory check-saved-prefs
	$(MAKE) --no-print-directory check-clock

# Boots from good, damaged and missing disks, and restarts.
check-boot: image image-nokernel $(TEST_DISK) $(ZERO_DISK) $(CORRUPT_DISK) \
            $(NO_TRACK_ZERO_DISK)
	sectors=$$(( ($$(stat -c %s $(TEST_DISK)) + 511) / 512 )) && \
	$(BOOT_CHECK) --no-ps2 --disk $(TEST_DISK) "Hombre loader" \
	    "kernel loaded: entry=0xffffffff801" "Hombre kernel booted" "usable memory:" \
	    "gdt loaded" "idt loaded" "breakpoint ok" "lower half unmapped" "cpu0 percpu ok" \
	    "apic: timer 1000 Hz" "kHz from pit" \
	    "framebuffer: " "pci: " "virtio-blk: $$sectors sectors" "virtio-blk: read ok" \
	    "disk: DMS SIMPLE, 80 tracks" "volume: HombreTest (OFS)" "  S/" "  C/" "  Hello" \
	    "S:Startup-Sequence:" "  Echo \"Hombre test startup\"" "usb: no controller" \
	    "ps2: no controller" \
	    "m68k: video standard PAL" \
	    "intuition: screen opened 640x512" \
	    "startup: running S:Startup-Sequence" "intuition: window opened HombreShell" \
	    "m68k: running C:Version" "Hombre test version 1" "m68k: C:Version returned 0" \
	    "startup: ended, returned 0" \
	    "boot: the boot shell ended" "boot: the system runs on, F12 opens the monitor"
	sectors=$$(( ($$(stat -c %s $(TEST_DISK)) + 511) / 512 )) && \
	$(BOOT_CHECK) --disk $(TEST_DISK) --disk1 $(TEST_DISK) \
	    "virtio-blk: read ok" "volume: HombreTest (OFS)" \
	    "drive 1: virtio-blk: $$sectors sectors" "drive 1: virtio-blk: read ok" \
	    "drive 1: disk: DMS SIMPLE, 80 tracks" "drive 1: volume: HombreTest (OFS)" \
	    "drive 2: no disk" "drive 3: no disk" "m68k: C:Version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "f12 r y" --after "warm: restart" \
	    --absent "panic:" "Hombre kernel booted" "kernel heap ok" \
	    "warm: started by a restart" "startup: ended, returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "f12 r shift-y" \
	    --absent "warm: restart" "monitor: open" "monitor: machine reset"
	$(BOOT_CHECK) --disk $(ZERO_DISK) "virtio-blk: 2 sectors" "disk: unknown format" \
	    "halting"
	$(BOOT_CHECK) --disk $(CORRUPT_DISK) "disk: dms error: TrackCrc track 0" \
	    "halting"
	$(BOOT_CHECK) --disk $(NO_TRACK_ZERO_DISK) \
	    "disk: DMS: 1 tracks hold no data (DMS!!ERR), the first track 0" \
	    "disk: DMS: track 0 is missing from the archive: no boot block" \
	    "disk: no file system: not a DOS disk" "halting"
	$(BOOT_CHECK) --no-disk "Hombre kernel booted" "framebuffer: " "pci: " \
	    "no boot disk" "halting"
	$(BOOT_CHECK) --no-disk --no-kernel "KERNEL.ELF not found"
	$(BOOT_CHECK) --no-disk --no-gop "no framebuffer" "halting"

# Hard disks on each bus, and disk images picked from one in the monitor.
check-disks: image $(TEST_DISK) $(TEST_HDF) $(TEST_HDF4K) $(BROWSE_HDF) $(ADFTOOL)
	cp $(TEST_HDF) $(BUILD)/check.hdf
	$(BOOT_CHECK) --disk $(TEST_DISK) --hdf $(BUILD)/check.hdf \
	    "hd0: virtio 16448 sectors" "hd0: table none, 1 partitions" \
	    "hd0: DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "m68k: C:Version returned 0"
	$(BOOT_CHECK) --no-disk --hdf $(BUILD)/check.hdf \
	    --keys "e c h o spc h e j spc shift-less d h 0 shift-dot n o t e ret w h y ret" \
	    "hd0: DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "startup: running S:Startup-Sequence" "m68k: C:Version returned 0" \
	    "startup: ended, returned 0" "shell: builtin echo returned 0" \
	    "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/check.hdf note)" = "hej"
	$(BOOT_CHECK) --no-disk --hdf $(BUILD)/check.hdf \
	    --keys "e c h o spc d a spc shift-less shift-less d h 0 shift-dot n o t e ret w h y ret" \
	    "shell: builtin echo returned 0" "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/check.hdf note)" = "$$(printf 'hej\nda')"
	cp $(TEST_HDF) $(BUILD)/check.hdf
	$(BOOT_CHECK) --no-disk --hdf $(BUILD)/check.hdf --hdf-bus ahci \
	    --keys "e c h o spc h e j spc shift-less d h 0 shift-dot n o t e ret w h y ret" \
	    "ahci: port 1: QEMU HARDDISK, 16448 sectors, 512-byte sectors" \
	    "hd1: DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "startup: ended, returned 0" "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/check.hdf note)" = "hej"
	cp $(TEST_HDF) $(BUILD)/check.hdf
	$(BOOT_CHECK) --no-disk --hdf $(BUILD)/check.hdf --hdf-bus nvme \
	    --keys "e c h o spc h e j spc shift-less d h 0 shift-dot n o t e ret w h y ret" \
	    "nvme: ns 1: 16448 sectors, 512-byte sectors" \
	    "hd1: DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "startup: ended, returned 0" "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/check.hdf note)" = "hej"
	cp $(TEST_HDF) $(BUILD)/check.hdf
	$(BOOT_CHECK) --no-disk --hdf $(BUILD)/check.hdf --hdf-bus nvme4k \
	    --keys "e c h o spc h e j spc shift-less d h 0 shift-dot n o t e ret w h y ret" \
	    "nvme: ns 1: 2056 sectors, 4096-byte sectors" \
	    "hd1: DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "startup: ended, returned 0" "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/check.hdf note)" = "hej"
	cp $(TEST_HDF4K) $(BUILD)/check.hdf
	$(BOOT_CHECK) --no-disk --hdf $(BUILD)/check.hdf --hdf-bus nvme4k \
	    --keys "e c h o spc h e j spc shift-less d h 0 shift-dot n o t e ret w h y ret" \
	    "hd1: table GPT, 1 partitions" \
	    "hd1: DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "startup: ended, returned 0" "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/check.hdf note)" = "hej"
	cp $(BROWSE_HDF) $(BUILD)/browse-check.hdf
	$(BOOT_CHECK) --no-disk --hdf $(BUILD)/browse-check.hdf \
	    --keys "f12 tab down ret ret ret ret f12 d i r spc d f 1 shift-dot ret" \
	    "dos: DF1: disk changed to HombreTest" "monitor: insert DF1 DH0:Disks/test.dms" \
	    "shell: line: dir df1:"
	cp $(BROWSE_HDF) $(BUILD)/browse-check.hdf
	$(BOOT_CHECK) --no-disk --hdf $(BUILD)/browse-check.hdf \
	    --keys "f12 tab down ret ret ret ret f12 f12 tab down e f12 d i r spc d f 1 shift-dot ret" \
	    "dos: DF1: disk changed to HombreTest" "dos: DF1: disk removed" \
	    "monitor: insert DF1 DH0:Disks/test.dms" "monitor: eject DF1" \
	    "shell: line: dir df1:"

# "echo <letter>" and Return, joined by & so that --hmp-after sends the keys
# in one write, each held 20 ms: all of them are typed within C:Delay's wait.
TYPE_ECHO = sendkey e 20&sendkey c 20&sendkey h 20&sendkey o 20&sendkey spc 20&sendkey $(1) 20&sendkey ret 20

# The shell: its line editor, its commands and its scrollback.
check-shell: image $(TEST_DISK) $(SLOW_DISK)
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "v e r s i o n ret z z z ret bracket_left apostrophe semicolon ret" \
	    "usb: keyboard ready" "shell: ready" "shell: line: version" \
	    "m68k: C:version returned 0" "shell: line: zzz" "shell: unknown command zzz" \
	    "shell: line: \\xe5\\xe4\\xf6"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "c d spc c ret c d ret c d spc shift-7 ret e c h o spc h e j ret p a t h ret w h y ret up up up spc a ret up down down spc y ret e c x o spc h i left left left left backspace h ret" \
	    "shell: builtin cd returned 0" "HombreTest:C" "hej" \
	    "shell: builtin echo returned 0" "Current_directory" \
	    "shell: builtin path returned 0" "The last command did not set a return code" \
	    "shell: builtin why returned 0" "shell: line: echo hej a" "shell: line:  y" \
	    "shell: line: echo hi"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "n e w s h e l l ret v e r s i o n ret" \
	    "shell: new shell 2" "New Shell process 2" "shell: builtin newshell returned 0" \
	    "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "n e w s h e l l spc f r o m spc n o s u c h ret v e r s i o n ret" \
	    "shell: new shell 2" "Cannot open FROM file nosuch" "New Shell process 2" \
	    "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "n e w s h e l l spc c o n shift-dot 0 shift-7 5 0 shift-7 4 0 0 shift-7 1 3 0 shift-7 t shift-7 c l o s e ret v e r s i o n ret" \
	    "shell: new shell 2 at 0/50/400/130" "New Shell process 2" \
	    "shell: builtin newshell returned 0" "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "n e w s h e l l spc n e w c o n shift-dot shift-7 5 0 shift-7 4 0 0 shift-7 1 3 0 shift-7 shift-7 n o s i z e spc n o s u c h ret v e r s i o n ret" \
	    "shell: new shell 2 at 0/50/400/130" "Cannot open FROM file nosuch" "New Shell process 2" \
	    "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "n e w s h e l l spc r a m shift-dot x ret v e r s i o n ret" \
	    --absent "shell: new shell" "NewShell: cannot open a new shell" \
	    "shell: builtin newshell returned 20" "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "e x e c u t e spc s shift-dot a r g t e s t spc x ret e x e c u t e spc s shift-dot a r g t e s t ret" \
	    "hello, x 1 nobody" 'EXECUTE: Parameters unsuitable for key "name/A,greeting"' \
	    "mandatory argument not given"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "a l i a s spc h i spc e c h o spc h e l l o ret h i spc x ret n e w s h e l l ret g r e e t spc y ret" \
	    "shell: line: hi x" "hello x" "New Shell process 2" "startup-y"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "n e w s h e l l ret e x e c u t e spc s shift-dot e n d p a r e n t ret" \
	    --absent "after-child" --absent "after-parent" \
	    "New Shell process 2" "before-end" "exec: task HombreShell ended" "dos: CLI 2 ended"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "e x e c u t e spc s shift-dot n e s t 1 ret" --absent "nested too deep" \
	    "nest-bottom" "nest-back" "shell: builtin execute returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "e x e c u t e spc s shift-dot e n d l e s s ret v e r s i o n ret" \
	    --absent "panic:" --absent "out of heap memory" --absent "endless-back" \
	    "EXECUTE: Can't run the script" "out of memory" "shell: builtin execute returned 20" \
	    "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "n e w s h e l l ret e x e c u t e spc s shift-dot r e d i r e c t e d ret v e r s i o n ret" \
	    --absent "panic:" --absent "too deep for the host stack" \
	    "New Shell process 2" "shell: builtin execute returned 20" "m68k: C:version returned 0"
# QUIT and Ctrl+D end every script that waits for the one they stop, and the
# next one runs as before.
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "e x e c u t e spc s shift-dot q u i t o u t e r ret e x e c u t e spc s shift-dot q u i t f i l e ret e x e c u t e spc s shift-dot q u i t t e x t ret e x e c u t e spc s shift-dot n e s t 1 ret" \
	    --absent "after-quit" --absent "nested too deep" \
	    "shell: builtin execute returned 5" "shell: builtin execute returned 6" \
	    "shell: builtin execute returned 7" "nest-back" "shell: builtin execute returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "n e w s h e l l spc f r o m spc s shift-dot q u i t o u t e r ret v e r s i o n ret" \
	    --absent "after-quit" \
	    "New Shell process 2" "shell: builtin Execute returned 5" \
	    "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "e x e c u t e spc s shift-dot b r e a k o u t e r ret" \
	    --mouse-after "before-break" --mouse "sendkey ctrl-d;$(MONITOR_STEP);$(TYPE_VERSION)" \
	    --absent "after-break" \
	    "***Break" "shell: builtin execute returned 0" "m68k: C:version returned 0"
# Scrollback boot check: the full-screen shell shows 60 rows, so PageUp
# steps 59 rows. Enough empty lines pass one page; Shift+Up, PageUp and one
# wheel notch up (QEMU's mouse_move dz 1) scroll back, and a typed key
# returns to the bottom.
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "$(shell awk 'BEGIN { for (i = 0; i < 130; i++) printf "ret " }')" \
	    --mouse-after "shell: line: " \
	    --mouse "$(WAIT_4S);$(WAIT_4S);sendkey shift-up;$(MONITOR_STEP);sendkey pgup;$(MONITOR_STEP);mouse_move 0 0 1;$(MONITOR_STEP);sendkey x" \
	    "shell: view 1" "shell: view 60" "shell: view 63" "shell: view 0"
# Keys typed while S:Startup-Sequence waits in C:Delay reach the first prompt:
# ten lines of seven keys, more than the old 64-key queue held.
	$(BOOT_CHECK) --disk $(SLOW_DISK) --usb-kbd \
	    --hmp-after "startup: running S:Startup-Sequence" \
	        "$(call TYPE_ECHO,a);$(call TYPE_ECHO,b);$(call TYPE_ECHO,c);$(call TYPE_ECHO,d);$(call TYPE_ECHO,e);$(call TYPE_ECHO,f);$(call TYPE_ECHO,g);$(call TYPE_ECHO,h);$(call TYPE_ECHO,i);$(call TYPE_ECHO,j)" \
	    --absent "panic:" \
	    "startup: ended, returned 0" "shell: line: echo a" "shell: line: echo b" \
	    "shell: line: echo c" "shell: line: echo d" "shell: line: echo e" \
	    "shell: line: echo f" "shell: line: echo g" "shell: line: echo h" \
	    "shell: line: echo i" "shell: line: echo j"

# The system monitor on running, waiting and crashed programs. One opened at
# the sad disk first still shows every processor once a disk has started.
check-monitor: image $(TEST_DISK)
	$(BOOT_CHECK) --no-disk --swappable --smp 4 \
	    --hmp-after "disk: DF0: waiting for another disk" "sendkey f12" \
	    --hmp-after "monitor: open" "sendkey f12" \
	    --mouse-after "monitor: closed by F12" --mouse "swap 0 $(TEST_DISK)" \
	    --hmp-after "shell: ready" "sendkey f12" \
	    --after "shell: ready" "monitor: open" "monitor: cpus 4" "monitor: core load "
	$(BOOT_CHECK) --disk $(TEST_DISK) --smp 4 --keys "f12 x f12 v e r s i o n ret" \
	    "monitor: open" "monitor: closed" "monitor: cpus 4" "monitor: memory chip " \
	    "monitor: task " "acpi: 4 cpus, 4 enabled" "shell: line: version" \
	    "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "f12" \
	    --mouse-after "monitor: open" \
	    --mouse "$(MONITOR_STEP);$(MONITOR_CLOSE);$(TYPE_VERSION)" \
	    "monitor: open" "monitor: closed" "shell: line: version" \
	    "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "r u n spc s p i n t e s t ret" \
	    --mouse-after "spintest: spinning" \
	    --mouse "$(MONITOR_SELECT);sendkey ret" \
	    "monitor: inspect C:spintest pc="
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "r u n spc s p i n t e s t ret" \
	    --mouse-after "spintest: spinning" \
	    --mouse "$(MONITOR_SUSPEND);$(MONITOR_END);$(TYPE_VERSION)" \
	    "exec: suspended C:spintest" "exec: resumed C:spintest" \
	    "exec: task C:spintest ended with Stopped" "dos: CLI 2 ended" \
	    "m68k: C:version returned 0"
	for mode in i v; do \
	    $(BOOT_CHECK) --disk $(TEST_DISK) --keys "r u n spc s p i n t e s t spc $$mode ret" \
	        --mouse-after "spintest: spinning" --mouse "$(MONITOR_KILL);$(TYPE_VERSION)" \
	        --absent "panic:" --absent "watchdog:" \
	        "exec: task C:spintest ended with Stopped" "dos: CLI 2 ended" \
	        "m68k: C:version returned 0" || exit 1; \
	done
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "r u n spc c r a s h t e s t ret r u n spc s p i n t e s t ret" \
	    --mouse-after "spintest: spinning" \
	    --mouse "$(MONITOR_KILL);$(MONITOR_STEP);$(MONITOR_KILL)" \
	    "crashtest: waiting" "exec: removing C:crashtest" "is off its list" \
	    "dos: CLI 2 ended" "exec: task C:spintest ended with Stopped" "dos: CLI 3 ended"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "n e w s h e l l ret" \
	    --mouse-after "shell: new shell 2" \
	    --mouse "$(MONITOR_STEP);$(MONITOR_CORNER);mouse_move 66 50;$(MONITOR_STEP);mouse_button 1;mouse_button 0;$(MONITOR_STEP)" \
	    "exec: task HombreShell ended" "dos: CLI 2 ended"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "n e w s h e l l ret" \
	    --mouse-after "shell: new shell 2" \
	    --mouse "$(MONITOR_STEP);$(TYPE_CRASHTEST);$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_KILL);$(MONITOR_STEP);$(TYPE_VERSION);$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_KILL)" \
	    "crashtest: waiting" "exec: ending HombreShell" "m68k: C:version returned 0" \
	    "exec: closing HombreShell" "exec: task HombreShell ended" "dos: CLI 2 ended"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "n e w s h e l l ret" \
	    --mouse-after "shell: new shell 2" \
	    --mouse "$(MONITOR_STEP);$(TYPE_TIMER);$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_KILL);$(WAIT_4S);$(WAIT_4S);$(TYPE_VERSION)" \
	    --absent "exec: memory list is corrupt" \
	    "crashtest: timing" "exec: ending HombreShell" \
	    "exec: freed 2 blocks, 80 bytes, of an ended program; kept 1" \
	    "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "n e w s h e l l ret" \
	    --mouse-after "shell: new shell 2" \
	    --mouse "$(MONITOR_STEP);$(TYPE_ENDTEST);$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_KILL);$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_KILL)" \
	    --absent "m68k: running C:timertest" \
	    "crashtest: waiting" "exec: ending HombreShell" "exec: closing HombreShell"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "f12" \
	    --mouse-after "monitor: open" \
	    --mouse "$(MONITOR_STEP);sendkey k;$(MONITOR_STEP);sendkey y;$(MONITOR_STEP);sendkey f12;$(MONITOR_STEP)" \
	    "exec: closing Hombre Shell" "shell: boot shell ended"

# Tasks, timers and background programs.
check-tasks: image $(TEST_DISK)
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "t a s k t e s t ret t a s k t e s t spc 2 ret" \
	    "tasktest: signalled" "tasktest: preempted" "tasktest: blocked wait ok" \
	    "tasktest: run2" "tasktest: done" "m68k: C:tasktest returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "t i m e r t e s t ret" \
	    "timertest: timer ok" "timertest: abort ok" "timertest: delay ok" \
	    "m68k: C:timertest returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "r u n spc t i m e r t e s t ret v e r s i o n ret" \
	    "[CLI 2]" "m68k: C:version returned 0" "timertest: delay ok" \
	    "dos: CLI 2 ended, returned 0"
	bash tools/log_order.sh build/serial.log "shell: builtin run returned 0" \
	    "timertest: slept" "dos: CLI 2 ended, returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "t a s k t e s t spc f a u l t ret" \
	    --mouse-after "exec: task tasktest.fault ended with Illegal" \
	    --mouse "sendkey ctrl-c;sendkey v;sendkey e;sendkey r;sendkey s;sendkey i;sendkey o;sendkey n;sendkey ret" \
	    "exec: task tasktest.fault ended with Illegal" \
	    "exec: Wait interrupted by Ctrl+C" \
	    "m68k: Break at pc=" \
	    "m68k: C:version returned 0"

# The mouse, windows moved by it, and input.device.
check-input: image $(TEST_DISK)
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "m o u s e t e s t ret" \
	    --mouse-after "mousetest: ready" \
	    --mouse "mouse_move 10 -35;mouse_button 1;mouse_button 0;sendkey ctrl-c" \
	    "usb: mouse ready" "mousetest: ready" "mousetest: active" \
	    "mousetest: move at 130,111" "mousetest: select down at 130,111" \
	    "mousetest: select up at 130,111" "mousetest: break" \
	    "mouse: down 1 at 330,211" "mouse: up 1 at 330,211" \
	    "m68k: C:mousetest returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "m o u s e t e s t ret" \
	    --mouse-after "mousetest: ready" \
	    --mouse "mouse_move -100 -117;mouse_button 1;mouse_move 50 16;mouse_button 0;mouse_move 100 58;mouse_move 100 58;mouse_move 15 0;mouse_button 1;mouse_move -40 -23;mouse_button 0;sendkey ctrl-c" \
	    "mousetest: change at 250,120 size 240x160" "mousetest: newsize 200x130" \
	    "mousetest: change at 250,120 size 200x130" "mousetest: break" \
	    "m68k: C:mousetest returned 0"
# input.device: a handler at priority 60 makes X a Y and takes the press of
# Q out before the shell sees them, after the Z the program wrote; once it
# is taken out, keys go straight to the shell again. A handler left by a
# program the system monitor ends goes with it, and F12 works meanwhile. A
# handler that never returns is taken out once its block budget is used.
# While a program shows a copper list of its own, the keys and the mouse
# still reach its handler, F1 to F10 among them, as JOY0DAT still counts
# the mouse for the program, and the shell gets them again after it. A key
# and a button let go while such a program holds the interrupts off go up
# for the system too.
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "i n p u t t e s t ret" \
	    --mouse-after "inputtest: ready" \
	    --mouse "sendkey x;sendkey q;sendkey a;sendkey ret;$(MONITOR_STEP);$(TYPE_VERSION)" \
	    "input.device: added the handler inputtest at" "inputtest: qualifier 0" \
	    "inputtest: read zya" "input.device: removed the handler inputtest at" \
	    "inputtest: done" "m68k: C:inputtest returned 0" "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "i n p u t t e s t spc c o p p e r ret" \
	    --mouse-after "inputtest: copper list shown" \
	    --mouse "$(F_KEYS);$(MOUSE_CLICK);$(MONITOR_STEP);$(TYPE_VERSION)" --absent "panic:" \
	    "input.device: added the handler inputtest at" "inputtest: F1 to F10 came" \
	    "inputtest: the mouse came" "inputtest: JOY0DAT moved" \
	    "input.device: removed the handler inputtest at" "inputtest: done" \
	    "m68k: C:inputtest returned 0" "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "i n p u t t e s t spc r e l e a s e ret" \
	    --mouse-after "inputtest: hold Shift and the button" \
	    --mouse "mouse_button 1;sendkey shift 1500;$(MONITOR_STEP);mouse_button 0" \
	    --absent "panic:" "inputtest: let go while away" "inputtest: done" \
	    "m68k: C:inputtest returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "r u n spc i n p u t t e s t spc w a i t ret" \
	    --mouse-after "inputtest: waiting" \
	    --mouse "$(MONITOR_KILL);$(MONITOR_STEP);$(TYPE_VERSION)" \
	    "input.device: added the handler inputtest at" \
	    "input.device: removed the handler inputtest at" "its program was ended" \
	    "dos: CLI 2 ended" \
	    "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "r u n spc i n p u t t e s t spc s p i n ret" \
	    --mouse-after "inputtest: waiting" \
	    --mouse "sendkey f12;$(MONITOR_STEP);sendkey f12;$(MONITOR_STEP);$(TYPE_VERSION)" \
	    "input.device: removed the handler inputtest at" "Budget" "monitor: open" \
	    "monitor: closed" "m68k: C:version returned 0"

# Chip interrupts, copper lists and direct drawing by programs.
check-chips: image $(TEST_DISK)
	$(BOOT_CHECK) --smp 2 --disk $(TEST_DISK) --keys "c i a t e s t spc c ret" \
	    --mouse-after "shell: a program closed the boot shell's window, opened again" \
	    --mouse "$(MONITOR_STEP);$(MONITOR_STEP);sendkey f12;$(MONITOR_STEP)" \
	    --absent "panic:" --absent "halting" \
	    "cia: ciaa.resource bit 0 taken" "ciatest: timer A ran its handler" \
	    "ciatest: crashing" "dos: C:ciatest ended with Illegal" \
	    "interrupts: given back for an ended program" "op=0xf620" \
	    "shell: a program closed the boot shell's window, opened again" "monitor: open"
	$(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "b l i t t e s t ret b l i t t e s t spc k ret v e r s i o n ret" \
	    --absent "panic:" --absent "exec: took the handler of interrupt" \
	    "blittest: graphics had the blitter interrupt" \
	    "blittest: the blitter interrupt ran its handler" \
	    "blittest: graphics has the blitter interrupt again" \
	    "exec: interrupt vector 6 given back for an ended program" \
	    "m68k: C:version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "b e a m t e s t ret" \
	    --absent "panic:" --absent "beamtest: the copper interrupt came late" \
	    --absent "beamtest: the vertical blank came late" \
	    "beamtest: the copper interrupt came at its line" \
	    "beamtest: the vertical blank came at its line" \
	    "interrupts: given back for an ended program" "m68k: C:beamtest returned 0"
	rm -f $(SPLIT_SHOTS)-*.ppm && \
	HOMBRE_BUILD=$(BUILD) $(BOOT_CHECK) --disk $(TEST_DISK) --keys "s p l i t t e s t ret" \
	    --mouse-after "display: chip set shown" --mouse "$(SPLIT_RUN)" \
	    --absent "panic:" "splittest: split display shown" \
	    "interrupts: given back for an ended program" "m68k: C:splittest returned 0" && \
	for n in 1 2 3 4 5 6; do \
	    python3 -I tools/ppm_split.py $(SPLIT_SHOTS)-$$n.ppm 00FF00 0000FF FF0000 || exit 1; \
	done
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "c g x t e s t ret" \
	    "cgxtest: mode 51001042" "cgxtest: locked ARGB32" "cgxtest: done" \
	    "m68k: C:cgxtest returned 0"

# Workbench started from the shell, and the programs it starts.
check-loadwb: image $(TEST_DISK)
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "l o a d w b ret" \
	    "m68k: running C:loadwb" "m68k: C:loadwb returned 0" \
	    "workbench: started" "workbench: volume HombreTest" \
	    "workbench: started wbtest" "shell: new shell" \
	    "dos: process wbtest ended, returned 0" "workbench: wbtest ended"
	bash tools/log_order.sh build/serial.log "workbench: started wbtest" "shell: new shell" \
	    "dos: process wbtest ended, returned 0" "workbench: wbtest ended"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "w b t a s k ret" \
	    "m68k: C:wbtask returned 0" "workbench: started" \
	    "dos: process workbench.task ended, returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --keys "w b t a s k spc o l d ret" \
	    --absent "ended task workbench.task" \
	    "m68k: C:wbtask returned 0" "workbench: started" \
	    "dos: process workbench.task ended, returned 0"

# Failures that stop the machine: a page fault early in the boot, a double
# fault on a stack that is not mapped, an interrupt no handler expects, a
# task stack that overflows onto its guard page, and an interrupt on another
# processor, which hands the machine to the boot one. Then, in a running
# system, the faults the fault command of kernel 6 makes in the shell's task
# and inside the timer interrupt of the boot processor and of another one.
# Each leaves the monitor opening on F12, on the PS/2 keyboard before the
# boot drives it and on the USB one after, with what failed in it, and
# Reboot working. A processor that runs on with interrupts off is found by
# the others, or alone by its cycle counter, and stopped; one that takes no
# NMI either is stopped by its watcher, and a boot processor gone that way
# leaves the machine to another, whose Reboot resets it. A command that
# runs on for good with interrupts on stops nothing: the monitor opens over
# it, and Reboot works. The end of the machine's work leaves the monitor
# as a failure does. A CPU exception in translated code ends only the
# program that ran it, as a bus error. A processor held for seconds with
# interrupts on, as a machine that does not run it holds it, is not hung.
#
# Then the failsafe's own failures: a restart that faults or hangs resets
# the machine; a report that faults once goes on without the screen, and
# one that faults again leaves the PS/2 keyboard's Ctrl+Alt+Del; a monitor
# that hangs with interrupts off is cut short by the cycle counter and
# leaves the keyboards working; without the USB part the PS/2 keyboard goes
# on past what the USB queues hold; faults in the loop itself leave
# Ctrl+Alt+Del; and an xHCI lock held as the machine stopped is freed.
PS2_TYPE = $(subst ; ,;,$(foreach key,$(1),sendkey $(key);))
.PHONY: check-failsafe
check-failsafe: $(FAULT_TESTS:%=image-fault%) $(TEST_DISK)
	$(BOOT_CHECK) --no-disk --fault-test 1 $(FAILSAFE_REBOOT) "fault test: 1" \
	    "*** exception 14 #PF (page fault)" "error: 0x0" "cs: 0x8 rflags: 0x" "ss: 0x10" \
	    "cr2: 0x1000 cr3" "panic: cpu 0" \
	    "failsafe: the system stopped: Page fault (#PF) on cpu 0" \
	    "address 0000000000001000  error 0" "failsafe: F12 opens the monitor; no timer runs" \
	    "monitor: open" "monitor: reboot" "monitor: machine reset"
	$(BOOT_CHECK) --no-disk --fault-test 2 $(FAILSAFE_REBOOT) "fault test: 2" \
	    "*** exception 8 #DF (double fault)" "cs: 0x8 rflags: 0x" "rsp: 0x1000 ss: 0x10" \
	    "failsafe: the system stopped: Double fault (#DF) on cpu 0" "monitor: open" \
	    "monitor: machine reset"
	$(BOOT_CHECK) --no-disk --fault-test 3 $(FAILSAFE_REBOOT) "fault test: 3" \
	    "*** unexpected interrupt 128" "cs: 0x8 rflags: 0x" \
	    "failsafe: the system stopped: Unexpected interrupt 128 on cpu 0" "monitor: open" \
	    "monitor: machine reset"
	$(BOOT_CHECK) --no-disk --fault-test 4 $(FAILSAFE_REBOOT) "fault test: 4" \
	    "fault test: guard page 0xffffc10000000000" \
	    "*** exception 8 #DF (double fault)" "rsp: 0xffffc10000001000 ss: 0x10" \
	    "cr2: 0xffffc10000000ff8" \
	    "failsafe: the system stopped: Double fault (#DF) on cpu 0" "monitor: open" \
	    "warm: restart" "warm: started by a restart"
	rm -f $(FAILSAFE_SHOT)
	$(BOOT_CHECK) --no-disk --smp 4 --fault-test 5 $(FAILSAFE_SHOT_REBOOT) \
	    $(SMP_FAULT_MARKERS)
	python3 -I tools/ppm_colours.py $(FAILSAFE_SHOT) aaaaaa $(FAILSAFE_WARNING)
	for test in "p f|Page fault (#PF) on cpu" "g p|General protection fault (#GP) on cpu" \
	        "u d|Invalid opcode (#UD) on cpu" "p a n i c|Kernel panic on cpu" \
	        "s t a c k|Double fault (#DF) on cpu" "i r q spc 0|Page fault (#PF) on cpu 0" \
	        "i r q spc 2|Page fault (#PF) on cpu 2"; do \
	    rm -f $(FAILSAFE_SHOT) && \
	    $(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) --keys "f a u l t spc $${test%%|*} ret" \
	        $(FAILSAFE_SHOT_REBOOT) "fault test: " \
	        "failsafe: the system stopped: $${test#*|}" "monitor: open" "monitor: reboot" \
	        "warm: restart" "warm: started by a restart" && \
	    python3 -I tools/ppm_colours.py $(FAILSAFE_SHOT) aaaaaa $(FAILSAFE_WARNING) || exit 1; \
	done
	$(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) --keys "f a u l t spc p f ret" \
	    $(FAILSAFE_REBOOT) "failsafe: the system stopped: Page fault (#PF) on cpu" \
	    "address 0000000000001000" "ran task Hombre Shell" "monitor: open" \
	    "monitor: cpus $(CORES)"
	$(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) --keys "f a u l t spc s p i n spc 2 ret" \
	    $(FAILSAFE_REBOOT) "watchdog: cpu 2 has had interrupts off for" \
	    "watchdog: cpu 2 hung with interrupts off for" "failsafe: cpu 0 takes over from cpu 2" \
	    "failsafe: the system stopped: Hung with interrupts off for" "monitor: open" \
	    "warm: started by a restart"
	$(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) --keys "f a u l t spc s p i n spc 0 ret" \
	    $(FAILSAFE_REBOOT) "watchdog: cpu 0 has had interrupts off for" \
	    "watchdog: cpu 0 hung with interrupts off for" \
	    "failsafe: the system stopped: Hung with interrupts off for" "monitor: open" \
	    "warm: started by a restart"
	$(BOOT_CHECK) --smp 1 --fault-test 6 --disk $(TEST_DISK) \
	    --keys "f a u l t spc s p i n spc 0 ret" $(FAILSAFE_REBOOT) \
	    "smp: the cycle counter watches cpu 0 for hangs" \
	    "watchdog: cpu 0 has had interrupts off for" \
	    "watchdog: cpu 0 hung with interrupts off for" \
	    "failsafe: the system stopped: Hung with interrupts off for" "monitor: open" \
	    "warm: started by a restart"
	$(BOOT_CHECK) --timeout 120 --fault-test 6 --disk $(TEST_DISK) --keys "f a u l t spc n m i spc 2 ret" \
	    $(FAILSAFE_REBOOT) "and took no NMI" \
	    "failsafe: the system stopped: Hung with interrupts off for" "monitor: open" \
	    "warm: started by a restart"
	$(BOOT_CHECK) --timeout 120 --fault-test 6 --disk $(TEST_DISK) --keys "f a u l t spc n m i spc 0 ret" \
	    $(FAILSAFE_REBOOT) "watchdog: cpu 0 hung with interrupts off for" \
	    "failsafe: cpu 0 does not answer, cpu" "monitor: open" "monitor: machine reset"
	for cores in 1 4; do \
	    $(BOOT_CHECK) --smp $$cores --fault-test 6 --disk $(TEST_DISK) \
	        --keys "f a u l t spc l o o p ret" \
	        --hmp-after "fault test: loop" "sendkey f12;sendkey r;sendkey y" \
	        --absent "panic:" --absent "failsafe:" "fault test: loop" "monitor: open" \
	        "monitor: task Hombre Shell" "warm: restart" "warm: started by a restart" || exit 1; \
	done
	for cores in 1 4; do \
	    $(BOOT_CHECK) --smp $$cores --fault-test 6 --disk $(TEST_DISK) \
	        --keys "f a u l t spc h a l t ret" $(FAILSAFE_REBOOT) --absent "panic:" \
	        "fault test: halt" "halting" "failsafe: the system stopped: The boot stopped" \
	        "failsafe: fault test: halt" "monitor: open" "warm: started by a restart" \
	        || exit 1; \
	done
	for cores in 1 4; do \
	    $(BOOT_CHECK) --smp $$cores --fault-test 6 --disk $(TEST_DISK) \
	        --keys "h o l e t e s t ret v e r s i o n ret" \
	        --absent "panic:" --absent "failsafe:" "holetest: reading past the top" \
	        "m68k: #PF in translated code at rip" "dos: C:holetest ended with BusError" \
	        "m68k: C:version returned 0" || exit 1; \
	done
	for test in "4|2" "1|0"; do \
	    $(BOOT_CHECK) --smp $${test%%|*} --fault-test 6 --disk $(TEST_DISK) \
	        --keys "f a u l t spc s t a l l spc $${test#*|} ret" \
	        --hmp-after "ms with interrupts on" "$(call PS2_TYPE,v e r s i o n ret)" \
	        --absent "failsafe:" --absent "hung with" "fault test: stall" \
	        "watchdog: cpu $${test#*|} was held for" "m68k: C:version returned 0" \
	        || exit 1; \
	done
	for cpu in 0 2; do \
	    $(BOOT_CHECK) --smp 4 --fault-test 6 --disk $(TEST_DISK) \
	        --keys "f a u l t spc h e l d spc $$cpu ret" \
	        --hmp-after "watchdog: cpu $$cpu was held for" \
	            "$(call PS2_TYPE,v e r s i o n ret)" \
	        --absent "failsafe:" --absent "hung with" "fault test: held" \
	        "ms with interrupts off" "m68k: C:version returned 0" \
	        || exit 1; \
	done
	$(BOOT_CHECK) --smp 1 --fault-test 6 --disk $(TEST_DISK) \
	    --keys "f a u l t spc h e l d spc 0 ret" \
	    --hmp-after "fault test: held" \
	        "$(foreach second,1 2 3 4 5 6 7 8,$(WAIT_1S);)$(call PS2_TYPE,v e r s i o n ret)" \
	    --absent "failsafe:" --absent "hung with" "fault test: held" \
	    "m68k: C:version returned 0"
	$(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) --keys "f a u l t spc w a r m ret" \
	    $(FAILSAFE_REBOOT) "fault test: warm" "failsafe: F12 opens the monitor" \
	    "monitor: reboot" "warm: restart" "fault test: the failsafe fails" \
	    "warm: exception 14 at rip" "warm: restart failed, resetting: it faulted" \
	    "monitor: machine reset"
	$(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) --keys "f a u l t spc w a r m h a n g ret" \
	    $(FAILSAFE_REBOOT) "fault test: warmhang" "monitor: reboot" "warm: restart" \
	    "fault test: the failsafe fails" "warm: restart failed, resetting: it hung" \
	    "monitor: machine reset"
	$(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) --keys "f a u l t spc r e p o r t ret" \
	    $(FAILSAFE_REBOOT) "fault test: the failsafe fails" \
	    "failsafe: the report faulted: #PF at rip" \
	    "failsafe: the system stopped: Page fault (#PF) on cpu" "monitor: open" \
	    "monitor: reboot" "warm: started by a restart"
	$(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) \
	    --hmp-after "shell: ready" "$(call PS2_TYPE,f a u l t spc r e p o r t 2 ret)" \
	    --hmp-after "only the PS/2 keyboard is left" "sendkey ctrl-alt-delete" \
	    "fault test: report2" "failsafe: the report faulted: #PF at rip" \
	    "failsafe: only the PS/2 keyboard is left: Ctrl+Alt+Del resets" \
	    "failsafe: Ctrl+Alt+Del pressed" "monitor: machine reset"
	$(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) --keys "f a u l t spc m o n h a n g ret" \
	    --hmp-after "failsafe: a hang in the monitor" "sendkey ctrl-alt-delete" \
	    "fault test: the failsafe fails" \
	    "failsafe: a hang in the monitor at rip" "failsafe: Ctrl+Alt+Del pressed" \
	    "monitor: machine reset"
	$(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) \
	    --hmp-after "shell: ready" "$(call PS2_TYPE,f a u l t spc u s b ret)" \
	    --hmp-after "in the USB pump at rip" \
	    "$(call PS2_TYPE,a b c d e f g h i j k l m n o p q r s t f12 r y)" \
	    "failsafe: #PF in the USB pump at rip" "monitor: open" "monitor: reboot" \
	    "warm: started by a restart"
	$(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) \
	    --hmp-after "shell: ready" "$(call PS2_TYPE,f a u l t spc r o u n d ret)" \
	    --hmp-after "only the PS/2 keyboard is left" "sendkey ctrl-alt-delete" \
	    "fault test: round" "failsafe: #PF in the loop at rip" "failsafe: too many faults" \
	    "failsafe: only the PS/2 keyboard is left: Ctrl+Alt+Del resets" \
	    "failsafe: Ctrl+Alt+Del pressed" "monitor: machine reset"
	$(BOOT_CHECK) --fault-test 6 --disk $(TEST_DISK) --keys "f a u l t spc x l o c k ret" \
	    $(FAILSAFE_REBOOT) "fault test: xlock" \
	    "failsafe: the USB controller was in use as the system stopped" "monitor: open" \
	    "monitor: reboot" "warm: started by a restart"

# The boot log at the sad disk: Shift shows it (its dark blue), Shift again
# takes it away and the sad disk (its blue) is drawn on a cleared screen,
# Shift shows it once more. Page Up twice shows older lines, Page Down twice
# the newest again. F12 opens the monitor over the log and over the sad disk,
# and the log comes back when the window closes. On the PS/2 keyboard and on
# a USB one.
SAD_LOG_SHOTS := $(BUILD)/sad-log
SAD_LOG_KEYS := $(MONITOR_STEP);sendkey shift;$(MONITOR_STEP);$(MONITOR_STEP); \
    screendump $(SAD_LOG_SHOTS)-1.ppm;sendkey shift;$(MONITOR_STEP);$(MONITOR_STEP); \
    screendump $(SAD_LOG_SHOTS)-2.ppm;sendkey shift;$(MONITOR_STEP);sendkey pgup; \
    $(MONITOR_STEP);sendkey pgup;$(MONITOR_STEP);$(MONITOR_STEP); \
    screendump $(SAD_LOG_SHOTS)-3.ppm;sendkey pgdn;$(MONITOR_STEP);sendkey pgdn; \
    $(MONITOR_STEP);sendkey f12;$(MONITOR_STEP);sendkey f12;$(MONITOR_STEP); \
    $(MONITOR_STEP);screendump $(SAD_LOG_SHOTS)-4.ppm;sendkey shift;$(MONITOR_STEP); \
    $(MONITOR_STEP);sendkey f12;$(MONITOR_STEP)
SAD_LOG_ORDER := "boot log: hidden" "boot log: older lines" "boot log: newest lines" \
    "monitor: open" "monitor: closed by F12" "boot log: hidden" "monitor: open"

check-sad-log: image
	for keyboard in "" --usb-kbd; do \
	    rm -f $(SAD_LOG_SHOTS)-*.ppm && \
	    $(BOOT_CHECK) --no-disk $$keyboard \
	        --hmp-after "disk: DF0: waiting for another disk" "$(subst ; ,;,$(SAD_LOG_KEYS))" \
	        --absent "panic:" --after "disk: DF0: waiting for another disk" \
	        $(SAD_LOG_ORDER) && \
	    bash tools/log_order.sh build/serial.log $(SAD_LOG_ORDER) && \
	    python3 -I tools/ppm_colours.py $(SAD_LOG_SHOTS)-1.ppm 000040 E0E0FF && \
	    python3 -I tools/ppm_colours.py $(SAD_LOG_SHOTS)-2.ppm 3464BE && \
	    ! python3 -I tools/ppm_colours.py $(SAD_LOG_SHOTS)-2.ppm 000040 > /dev/null && \
	    python3 -I tools/ppm_colours.py $(SAD_LOG_SHOTS)-3.ppm 000040 E0E0FF && \
	    ! cmp -s $(SAD_LOG_SHOTS)-1.ppm $(SAD_LOG_SHOTS)-3.ppm && \
	    python3 -I tools/ppm_colours.py $(SAD_LOG_SHOTS)-4.ppm 000040 E0E0FF || exit 1; \
	done

# The guest's window onto the Bochs adapter's video memory, asked for through
# fw_cfg: the boot finds it, writes through it, and starts the system as
# usual.
check-vram: image $(TEST_DISK)
	$(BOOT_CHECK) --disk $(TEST_DISK) --vram --absent "vram: window failed" \
	    "vram: window" "startup: running S:Startup-Sequence"

# The BIOS loader's image under QEMU's SeaBIOS: make check's first boot on
# the q35 and the pc machine with one processor and four; the monitor, the
# mouse and a Workbench through QEMU's USB keyboard and mouse; a machine
# without a display adapter, so without VBE; and the message for a missing
# kernel.
BIOS_CHECK := HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --bios
BIOS_BOOT_MARKERS := "HEPFL" "Hombre loader" "bios: memory map from e820" \
    "bios: rsdp at" "kernel loaded: entry=0xffffffff801" "bios: display mode " \
    "Hombre kernel booted" "framebuffer: " "virtio-blk: read ok" \
    "volume: HombreTest (OFS)" "m68k: C:Version returned 0" \
    "startup: ended, returned 0"

check-bios: image-bios $(IMAGE_BIOS_NOKERN) $(TEST_DISK)
	for machine in q35 pc; do \
	    for cores in 1 4; do \
	        echo "check-bios: $$machine, $$cores cpus"; \
	        $(BIOS_CHECK) --machine $$machine --smp $$cores --disk $(TEST_DISK) \
	            --absent "panic:" --absent "bios: error:" $(BIOS_BOOT_MARKERS) \
	            "acpi: $$cores cpus, $$cores enabled" "smp: $$cores cpus online" || exit 1; \
	    done; \
	done
	$(BIOS_CHECK) --smp 4 --disk $(TEST_DISK) --keys "f12 x f12 v e r s i o n ret" \
	    "monitor: open" "monitor: closed" "monitor: cpus 4" "shell: line: version" \
	    "m68k: C:version returned 0"
	$(BIOS_CHECK) --disk $(TEST_DISK) --keys "m o u s e t e s t ret" \
	    --mouse-after "mousetest: ready" \
	    --mouse "mouse_move 10 -35;mouse_button 1;mouse_button 0;sendkey ctrl-c" \
	    "usb: mouse ready" "mousetest: move at 130,111" \
	    "mousetest: select down at 130,111" "mousetest: select up at 130,111" \
	    "m68k: C:mousetest returned 0"
	$(BIOS_CHECK) --disk $(TEST_DISK) --keys "l o a d w b ret" \
	    "m68k: C:loadwb returned 0" "workbench: started" "workbench: volume HombreTest" \
	    "workbench: started wbtest" "dos: process wbtest ended, returned 0"
	$(BIOS_CHECK) --no-gop --no-disk --absent "bios: display mode " \
	    "bios: no VBE, no framebuffer" "Hombre kernel booted" "no framebuffer" "halting"
	$(BIOS_CHECK) --no-kernel --no-disk "HEPFL" "bios: error: KERNEL.ELF not found" \
	    "bios: stopped while reading KERNEL.ELF"

# A USB stick on the xHCI controller beside the keyboard, as the only hard
# disk: its DH0: is found and booted from, and the shell writes a file to
# it. Under UEFI and the BIOS, then again on a stick of 4096-byte blocks,
# whose partition sits in a GPT. boot_check.sh writes to a copy of each
# image, $(BUILD)/boot-check-stick.img, which is read back afterwards.
USB_WRITE_KEYS := e c h o spc h e j spc shift-less d h 0 shift-dot n o t e ret w h y ret

check-usb-storage: image image-bios $(TEST_HDF) $(TEST_HDF4K) $(ADFTOOL)
	$(BOOT_CHECK) --no-disk --usb-storage $(TEST_HDF) --keys "$(USB_WRITE_KEYS)" \
	    "usb: keyboard ready" "usb: storage 0 ready 16448 sectors QEMU QEMU HARDDISK" \
	    "DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "startup: ended, returned 0" "shell: builtin echo returned 0" \
	    "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/boot-check-stick.img note)" = "hej"
	$(BIOS_CHECK) --no-disk --usb-storage $(TEST_HDF) --keys "$(USB_WRITE_KEYS)" \
	    --absent "panic:" "usb: storage 0 ready 16448 sectors QEMU QEMU HARDDISK" \
	    "DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "startup: ended, returned 0" "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/boot-check-stick.img note)" = "hej"
	$(BOOT_CHECK) --no-disk --usb-storage-4k $(TEST_HDF4K) --keys "$(USB_WRITE_KEYS)" \
	    "usb: storage 0 ready 18560 sectors QEMU QEMU HARDDISK" \
	    "table GPT, 1 partitions" \
	    "DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "startup: ended, returned 0" "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/boot-check-stick.img note)" = "hej"

# The same stick on a USB 2.0 (EHCI) controller, typed at on the PS/2
# keyboard, under UEFI and the BIOS; then one stick on each controller,
# which both come up as disks; then a warm restart, after which the
# controller is taken up again and finds the stick once more. Last, the
# BIOS boots from a stick on an ICH9 controller with UHCI companions, which
# the kernel takes over from it and opens the settings on.
check-usb-ehci: image image-bios $(WARM_IMAGE) $(TEST_DISK) $(TEST_HDF) $(ADFTOOL)
	$(BOOT_CHECK) --no-disk --usb-storage-ehci $(TEST_HDF) --keys "$(USB_WRITE_KEYS)" \
	    --absent "panic:" "usb: ehci 0 port 1: mass storage" \
	    "usb: storage 0 ready 16448 sectors QEMU QEMU HARDDISK" \
	    "DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "startup: ended, returned 0" "shell: builtin echo returned 0" \
	    "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/boot-check-stick-ehci.img note)" = "hej"
	$(BIOS_CHECK) --no-disk --usb-storage-ehci $(TEST_HDF) --keys "$(USB_WRITE_KEYS)" \
	    --absent "panic:" "usb: storage 0 ready 16448 sectors QEMU QEMU HARDDISK" \
	    "DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "startup: ended, returned 0" "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/boot-check-stick-ehci.img note)" = "hej"
	$(BOOT_CHECK) --no-disk --usb-storage $(TEST_HDF) --usb-storage-ehci $(TEST_HDF) \
	    --absent "panic:" "usb: keyboard ready" \
	    "usb: storage 0 ready 16448 sectors QEMU QEMU HARDDISK" \
	    "usb: storage 1 ready 16448 sectors QEMU QEMU HARDDISK" \
	    "startup: ended, returned 0"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	    --disk $(TEST_DISK) --usb-storage-ehci $(TEST_HDF) --keys "f12 r y" \
	    --absent "panic:" --after "warm: restart" "warm: started by a restart" \
	    "usb: ehci 0 port 1: mass storage" "usb: storage 0 ready 16448 sectors" \
	    "startup: ended, returned 0"
	$(BIOS_CHECK) --disk $(TEST_DISK) --net --boot-usb-ehci --absent "panic:" \
	    "usb: ehci 0 port 1: mass storage 46f4:0001" "settings: none on the boot stick yet" \
	    "startup: ended, returned 0"

# The monitor's browser lists the FAT volume of a USB stick as USB0: beside
# the hard disk partitions. With no disk to boot from, the boot waits at the
# sad disk; the monitor opens there, puts an image from the stick in DF0:
# and closes, and the boot goes on from that disk. On the FAT32 stick the
# browser enters games, goes back up with Backspace and in again, and
# inserts the second test disk; on the FAT16 stick it inserts the test disk
# from the root, which the text file sorted after it would push aside were
# it listed. Last, a running system gets the second test disk in DF1:.
USB_BROWSE_START := --mouse-after "disk: DF0: waiting for another disk"
USB_BROWSE_GAMES := sendkey f12;$(MONITOR_STEP);sendkey tab;$(MONITOR_STEP);sendkey ret;$(MONITOR_STEP);sendkey ret;$(MONITOR_STEP);sendkey ret;$(MONITOR_STEP);sendkey backspace;$(MONITOR_STEP);sendkey ret;$(MONITOR_STEP);sendkey ret;$(MONITOR_STEP);sendkey f12
USB_BROWSE_ROOT := sendkey f12;$(MONITOR_STEP);sendkey tab;$(MONITOR_STEP);sendkey ret;$(MONITOR_STEP);sendkey ret;$(MONITOR_STEP);sendkey down;$(MONITOR_STEP);sendkey ret;$(MONITOR_STEP);sendkey f12
USB_BROWSE_TWO := --absent "panic:" ": USB0: FAT volume, 79872 sectors" \
    "monitor: insert DF0 USB0:games/test-disk2.dms" "volume: HombreTwo (OFS)" \
    "Hombre second startup" "startup: ended, returned 0"

$(BLANK_ADF): $(ADFTOOL)
	$(ADFTOOL) format $@ OFS Blank

# The shell writes a floppy and the host reads what it wrote back from the
# image it was saved to.
FLOPPY_WRITE_KEYS := "e c h o spc h e j spc shift-less d f 1 shift-dot n o t e ret w h y ret"
FLOPPY_WRITTEN := "shell: builtin echo returned 0" "shell: builtin why returned 0"
# A partition with the empty floppy as a file in a drawer.
FLOPPY_HDF := $(BUILD)/floppy-save.hdf
# Named here, as the rule below needs it as a prerequisite.
MKHDF := $(BUILD)/tools/mkhdf
$(FLOPPY_HDF): $(MKHDF) $(BLANK_ADF)
	$(MKHDF) --empty FFS Work --add DH0:Disks/blank.adf=$(BLANK_ADF) $@
FLOPPY_STICK := $(BUILD)/floppy-stick.img
$(FLOPPY_STICK): tools/make_usb_stick.sh $(BLANK_ADF)
	tools/make_usb_stick.sh $@ fat32 $(BLANK_ADF)=blank.adf

check-floppy-write: image $(WARM_IMAGE) $(FLOPPY_IMAGE) $(TEST_DISK) $(BLANK_ADF) $(FLOPPY_HDF) \
                    $(FLOPPY_STICK) $(ADFTOOL)
	# DF1: is the file itself, written back to its own drive.
	cp $(BLANK_ADF) $(BUILD)/floppy-check.adf
	$(BOOT_CHECK) --disk $(TEST_DISK) --disk1-rw $(BUILD)/floppy-check.adf \
	    --keys $(FLOPPY_WRITE_KEYS) "disk: DF0: write-protected: packed image" \
	    "disk: DF1: saved to its drive" $(FLOPPY_WRITTEN)
	test "$$($(ADFTOOL) cat $(BUILD)/floppy-check.adf note)" = "hej"
	# A read-only drive's disk is write-protected.
	$(BOOT_CHECK) --disk $(TEST_DISK) --disk1 $(BLANK_ADF) --keys $(FLOPPY_WRITE_KEYS) \
	    "disk: DF1: write-protected: read-only drive" "shell: builtin why returned 0"
	# A file of an FFS partition, inserted by the monitor.
	cp $(FLOPPY_HDF) $(BUILD)/floppy-check.hdf
	$(BOOT_CHECK) --disk $(TEST_DISK) --hdf $(BUILD)/floppy-check.hdf \
	    --keys "f12 tab down ret ret ret ret f12 e c h o spc h e j spc shift-less d f 1 shift-dot n o t e ret w h y ret" \
	    "monitor: insert DF1 DH0:Disks/blank.adf" \
	    "disk: DF1: saved to DH0:Disks/blank.adf" $(FLOPPY_WRITTEN)
	$(ADFTOOL) cat $(BUILD)/floppy-check.hdf Disks/blank.adf > $(BUILD)/floppy-check.adf
	test "$$($(ADFTOOL) cat $(BUILD)/floppy-check.adf note)" = "hej"
	# The same after a warm restart: the next kernel reads the file again.
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) --smp 4 \
	    --disk $(TEST_DISK) --hdf $(BUILD)/floppy-check.hdf \
	    --keys "f12 tab down ret down ret ret ret f12 f12 r y" --absent "panic:" \
	    --after "warm: DF1: saved to DH0:Disks/blank.adf" \
	    "warm: DF1: inserted from DH0:Disks/blank.adf" "startup: ended, returned 0"
	# A file on a USB stick.
	$(BOOT_CHECK) --disk $(TEST_DISK) --usb-storage $(FLOPPY_STICK) \
	    --keys "f12 tab down ret ret ret f12 e c h o spc h e j spc shift-less d f 1 shift-dot n o t e ret w h y ret" \
	    "monitor: insert DF1 USB0:blank.adf" \
	    "disk: DF1: saved to USB0:blank.adf" $(FLOPPY_WRITTEN)
	mcopy -n -i $(BUILD)/boot-check-stick.img@@1048576 ::blank.adf $(BUILD)/floppy-check.adf
	test "$$($(ADFTOOL) cat $(BUILD)/floppy-check.adf note)" = "hej"
	# A boot file, read from and saved to the boot stick; the same file from
	# USB0: in DF2: is in use already.
	$(BOOT_CHECK) --image $(notdir $(FLOPPY_IMAGE)) --boot-usb --disk $(TEST_DISK) \
	    --keys "f12 tab down ret ret ret f12 f12 tab down down ret down ret down down ret f12 e c h o spc h e j spc shift-less d f 1 shift-dot n o t e ret w h y ret" \
	    "monitor: insert DF1 BOOT:blank.adf" "disk: DF1: saved to BOOT:blank.adf" \
	    "monitor: insert DF2 USB0:blank.adf" "disk: DF2: write-protected: in DF1:" \
	    $(FLOPPY_WRITTEN)
	mcopy -n -i $(BUILD)/boot-check-boot-stick.img@@1048576 ::blank.adf $(BUILD)/floppy-check.adf
	test "$$($(ADFTOOL) cat $(BUILD)/floppy-check.adf note)" = "hej"

check-usb-browse: image image-bios $(USB_STICK) $(USB_STICK16)
	$(BOOT_CHECK) --no-disk --usb-storage $(USB_STICK) $(USB_BROWSE_START) \
	    --mouse "$(USB_BROWSE_GAMES)" $(USB_BROWSE_TWO)
	$(BIOS_CHECK) --no-disk --usb-storage $(USB_STICK) $(USB_BROWSE_START) \
	    --mouse "$(USB_BROWSE_GAMES)" $(USB_BROWSE_TWO)
	$(BOOT_CHECK) --no-disk --usb-storage $(USB_STICK16) $(USB_BROWSE_START) \
	    --mouse "$(USB_BROWSE_ROOT)" --absent "panic:" \
	    ": USB0: FAT volume, 30720 sectors" "monitor: insert DF0 USB0:test-disk.dms" \
	    "volume: HombreTest (OFS)" "m68k: C:Version returned 0" \
	    "startup: ended, returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --usb-storage $(USB_STICK) \
	    --keys "f12 tab down ret ret ret ret f12 d i r spc d f 1 shift-dot ret" \
	    --absent "panic:" "monitor: insert DF1 USB0:games/test-disk2.dms" \
	    "dos: DF1: disk changed to HombreTwo" "shell: line: dir df1:"

# Sticks plugged in after boot. On the xHCI controller beside the keyboard,
# under OVMF: a stick plugged in once the shell runs shows up as USB0:, the
# monitor puts the second test disk from it in DF1:, the stick is pulled
# out, its volume leaves, and plugged in again in the same port it is
# USB0: once more and gives the disk again. Under SeaBIOS the stick comes
# and goes once. On an EHCI controller the stick present at boot is pulled
# out and plugged in again, then inserted from; last, a stick goes into an
# empty EHCI controller. Every stick is the FAT32 one of check-usb-browse,
# read-only.
hotplug_add = drive_add 0 if=none,id=hp$(1),file=$(abspath $(USB_STICK)),format=raw,readonly=on;device_add usb-storage,id=hp$(1)dev,drive=hp$(1),bus=$(2).0,port=$(3)
hotplug_keys = $(subst @, ,$(subst $(space),;,$(foreach k,$(1),sendkey@$(k))))
space := $(subst ,, )
USB_HOTPLUG_INSERT := $(call hotplug_keys,f12 tab down ret ret ret ret f12)
USB_HOTPLUG_DIR := $(call hotplug_keys,d i r spc d f 1 shift-dot ret)
USB_HOTPLUG_DF1 := "monitor: insert DF1 USB0:games/test-disk2.dms" \
    "dos: DF1: disk changed to HombreTwo"

check-usb-hotplug: image image-bios $(TEST_DISK) $(USB_STICK)
	$(BOOT_CHECK) --disk $(TEST_DISK) --usb-kbd --absent "panic:" \
	    --hmp-after "shell: ready" "$(call hotplug_add,0,xhci,2)" \
	    --hmp-after "usb: storage 0: USB0: FAT volume" \
	        "$(USB_HOTPLUG_INSERT);$(USB_HOTPLUG_DIR)" \
	    --hmp-after "dos: DF1: disk changed to HombreTwo" "device_del hp0dev" \
	    --hmp-after "usb: storage 0 removed" "$(call hotplug_add,1,xhci,2)" \
	    --hmp-after "usb: storage 0: USB0: FAT volume" "$(USB_HOTPLUG_INSERT)" \
	    --after "usb: xhci 0 port 2: mass storage 46f4:0001" \
	    --after "usb: storage 0 removed" "usb: USB0: volume removed" \
	    "usb: xhci 0 port 2: device removed" \
	    "usb: xhci 0 port 2: mass storage 46f4:0001" \
	    "usb: storage 0 ready 81920 sectors QEMU QEMU HARDDISK" \
	    "usb: storage 0: USB0: FAT volume, 79872 sectors" $(USB_HOTPLUG_DF1)
	$(BIOS_CHECK) --disk $(TEST_DISK) --usb-kbd --absent "panic:" \
	    --hmp-after "shell: ready" "$(call hotplug_add,0,xhci,2)" \
	    --hmp-after "usb: storage 0: USB0: FAT volume" \
	        "$(USB_HOTPLUG_INSERT);$(USB_HOTPLUG_DIR)" \
	    --hmp-after "dos: DF1: disk changed to HombreTwo" "device_del hp0dev" \
	    --after "usb: storage 0: USB0: FAT volume" $(USB_HOTPLUG_DF1) \
	    "usb: storage 0 removed" "usb: USB0: volume removed"
	$(BOOT_CHECK) --disk $(TEST_DISK) --usb-storage-ehci $(USB_STICK) --absent "panic:" \
	    --hmp-after "shell: ready" "device_del stickehci" \
	    --hmp-after "usb: storage 0 removed" "$(call hotplug_add,0,ehci,1)" \
	    --hmp-after "usb: storage 1: USB0: FAT volume" \
	        "$(USB_HOTPLUG_INSERT);$(USB_HOTPLUG_DIR)" \
	    --after "usb: storage 0 removed" "usb: USB0: volume removed" \
	    "usb: ehci 0 port 1: device removed" "usb: ehci 0 port 1: mass storage 46f4:0001" \
	    "usb: storage 1 ready 81920 sectors QEMU QEMU HARDDISK" \
	    "usb: storage 1: USB0: FAT volume, 79872 sectors" $(USB_HOTPLUG_DF1)
	$(BIOS_CHECK) --disk $(TEST_DISK) --usb-ehci --absent "panic:" \
	    --hmp-after "shell: ready" "$(call hotplug_add,0,ehci,3)" \
	    "usb: ehci 0 port 3: mass storage 46f4:0001" \
	    "usb: storage 0 ready 81920 sectors QEMU QEMU HARDDISK" \
	    "usb: storage 0: USB0: FAT volume, 79872 sectors"
	$(BOOT_CHECK) --no-ps2 --usb-kbd --disk $(TEST_DISK) \
	    --hmp-after "shell: ready" "device_del kbd0" \
	    --hmp-after "usb: keyboard removed" "device_add usb-kbd,bus=xhci.0,port=1,id=kbd2" \
	    --hmp-after "usb: xhci 0 port 5: keyboard" "sendkey w;sendkey h;sendkey y;sendkey ret" \
	    --hmp-after "shell: builtin why returned 0" "sendkey f12" \
	    "usb: keyboard removed" "usb: xhci 0 port 5: keyboard" \
	    "shell: builtin why returned 0" "monitor: open"
	$(BOOT_CHECK) --no-ps2 --usb-device usb-mouse --disk $(TEST_DISK) \
	    --hmp-after "shell: ready" "device_add usb-kbd,bus=xhci.0,id=late" \
	    --hmp-after "usb: keyboard ready" "sendkey w;sendkey h;sendkey y;sendkey ret" \
	    --hmp-after "shell: builtin why returned 0" "sendkey f12" \
	    "usb: no keyboard found" "usb: keyboard ready" \
	    "shell: builtin why returned 0" "monitor: open"
	$(BOOT_CHECK) --no-ps2 --usb-kbd --usb-device usb-hub,bus=xhci.0,port=2,id=hub0 \
	    --disk $(TEST_DISK) \
	    --hmp-after "usb: hub on port 6" "device_add usb-kbd,bus=xhci.0,port=2.3,id=late" \
	    --hmp-after "usb: xhci 0 port 6.3: keyboard" "device_del kbd0;sendkey f12" \
	    "usb: xhci 0 port 6.3: keyboard" "monitor: open"
	$(BOOT_CHECK) --no-ps2 --usb-kbd --usb-device usb-hub,bus=xhci.0,port=2,id=hub0 \
	    --disk $(TEST_DISK) \
	    --hmp-after "shell: ready" "device_del hub0&device_add usb-hub,bus=xhci.0,port=2,id=hub1" \
	    --hmp-after "usb: hub on port 6" "sendkey f12" \
	    "usb: hub on port 6" "monitor: open"

# IDE disks on a PIIX3 controller, the slave of its secondary channel behind
# an empty CD-ROM drive, which is passed over: on the pc machine under UEFI
# and the BIOS, where the boot image is the primary master and holds the
# boot volume, and beside the q35 machine's AHCI controller. The shell
# writes a file to the disk, which is read back, and the monitor inserts a
# floppy image from it. Then a warm restart, after which the disk comes up
# again.
IDE_DISK_MARKERS := "secondary master: ATAPI, skipped" \
    "secondary slave: QEMU HARDDISK, 16448 sectors, 512-byte sectors" \
    "hd1: ide 16448 sectors" "hd1: DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable"

check-ide: image image-bios $(WARM_IMAGE_BIOS) $(TEST_HDF) $(BROWSE_HDF) $(ADFTOOL)
	cp $(TEST_HDF) $(BUILD)/ide-check.hdf
	$(BOOT_CHECK) --machine pc --no-disk --hdf $(BUILD)/ide-check.hdf --hdf-bus ide --net \
	    --keys "$(USB_WRITE_KEYS)" --absent "panic:" $(IDE_DISK_MARKERS) \
	    "settings: the boot volume is on hd0" "startup: ended, returned 0" \
	    "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/ide-check.hdf note)" = "hej"
	cp $(TEST_HDF) $(BUILD)/ide-check.hdf
	$(BIOS_CHECK) --machine pc --no-disk --hdf $(BUILD)/ide-check.hdf --hdf-bus ide --net \
	    --keys "$(USB_WRITE_KEYS)" --absent "panic:" $(IDE_DISK_MARKERS) \
	    "settings: the boot volume is on hd0" "startup: ended, returned 0" \
	    "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/ide-check.hdf note)" = "hej"
	cp $(TEST_HDF) $(BUILD)/ide-check.hdf
	$(BIOS_CHECK) --no-disk --hdf $(BUILD)/ide-check.hdf --hdf-bus ide \
	    --keys "$(USB_WRITE_KEYS)" --absent "panic:" "ahci: port 0: QEMU HARDDISK" \
	    $(IDE_DISK_MARKERS) "startup: ended, returned 0" "shell: builtin why returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/ide-check.hdf note)" = "hej"
	cp $(BROWSE_HDF) $(BUILD)/ide-browse.hdf
	$(BOOT_CHECK) --machine pc --no-disk --hdf $(BUILD)/ide-browse.hdf --hdf-bus ide \
	    --keys "f12 tab down ret ret ret ret f12 d i r spc d f 1 shift-dot ret" \
	    "dos: DF1: disk changed to HombreTest" "monitor: insert DF1 DH0:Disks/test.dms" \
	    "shell: line: dir df1:"
	cp $(TEST_HDF) $(BUILD)/ide-check.hdf
	$(BIOS_CHECK) --image $(notdir $(WARM_IMAGE_BIOS)) --machine pc --no-disk \
	    --hdf $(BUILD)/ide-check.hdf --hdf-bus ide --keys "f12 r y" \
	    --absent "panic:" --absent "a device did not stop" \
	    --absent "warm: restart failed" --after "warm: restart" \
	    "warm: started by a restart" \
	    "secondary slave: QEMU HARDDISK, 16448 sectors, 512-byte sectors" \
	    "hd1: DH0: HombreTest (OFS), 16384 blocks, bootpri 0, bootable" \
	    "startup: ended, returned 0"
	rm -f $(BUILD)/ide-check.hdf $(BUILD)/ide-browse.hdf

# A machine with one processor starts no others and has no system's lock to
# take, so make check boots one a few times as well: the shell runs commands,
# tasks wake and preempt each other, timer requests end in the foreground and
# in a command run beside the shell, Ctrl+C breaks a wait, and the monitor
# holds and ends a command that spins.
ONECORE_CHECK := tools/boot_check.sh --smp 1 --disk $(TEST_DISK) \
                 --absent "panic:" --absent "cpus run tasks"

check-onecore: image $(TEST_DISK)
	$(ONECORE_CHECK) --keys "v e r s i o n ret z z z ret" \
	    "smp: 1 cpus online" "shell: line: version" \
	    "m68k: C:version returned 0" "shell: unknown command zzz"
	$(ONECORE_CHECK) \
	    --keys "t a s k t e s t ret t a s k t e s t spc 2 ret t i m e r t e s t ret" \
	    "tasktest: signalled" "tasktest: preempted" "tasktest: blocked wait ok" \
	    "tasktest: run2" "tasktest: done" "m68k: C:tasktest returned 0" \
	    "timertest: timer ok" "timertest: abort ok" "timertest: delay ok" \
	    "m68k: C:timertest returned 0"
	$(ONECORE_CHECK) \
	    --keys "r u n spc t i m e r t e s t ret v e r s i o n ret" \
	    "[CLI 2]" "m68k: C:version returned 0" "timertest: delay ok" \
	    "dos: CLI 2 ended, returned 0"
	bash tools/log_order.sh build/serial.log "shell: builtin run returned 0" \
	    "timertest: slept" "dos: CLI 2 ended, returned 0"
	$(ONECORE_CHECK) --keys "t a s k t e s t spc f a u l t ret" \
	    --mouse-after "exec: task tasktest.fault ended with Illegal" \
	    --mouse "sendkey ctrl-c;$(TYPE_VERSION)" \
	    "exec: Wait interrupted by Ctrl+C" "m68k: Break at pc=" \
	    "m68k: C:version returned 0"
	$(ONECORE_CHECK) --keys "r u n spc s p i n t e s t ret" \
	    --mouse-after "spintest: spinning" \
	    --mouse "$(MONITOR_SUSPEND);$(MONITOR_END);$(TYPE_VERSION)" \
	    "exec: suspended C:spintest" "exec: resumed C:spintest" \
	    "exec: task C:spintest ended with Stopped" "dos: CLI 2 ended" \
	    "m68k: C:version returned 0"
	for mode in i v; do \
	    $(ONECORE_CHECK) --keys "r u n spc s p i n t e s t spc $$mode ret" \
	        --mouse-after "spintest: spinning" --mouse "$(MONITOR_KILL);$(TYPE_VERSION)" \
	        --absent "panic:" --absent "watchdog:" \
	        "exec: task C:spintest ended with Stopped" "dos: CLI 2 ended" \
	        "m68k: C:version returned 0" || exit 1; \
	done

# A fault on cpu 2 of four stops the other three, the one that waits for it
# included, and is reported once.
SMP_FAULT_MARKERS := "fault test: 5" "*** unexpected interrupt 128" "cs: 0x8 rflags: 0x" \
                     "panic: cpu 2" "smp: stopped 3 cpus" "failsafe: cpu 0 takes over from cpu 2" \
                     "failsafe: the system stopped: Unexpected interrupt 128 on cpu 2" \
                     "failsafe: F12 opens the monitor" "monitor: open" "warm: restart" \
                     "warm: started by a restart"

# A machine a failure stopped still opens the monitor on F12, which says what
# failed in its warning colour, and its Reboot starts the machine again:
# without a reset once the warm restart is ready, and with one before.
FAILSAFE_REBOOT := --hmp-after "failsafe: F12 opens the monitor" \
    "sendkey f12;sendkey r;sendkey y"
FAILSAFE_SHOT := $(BUILD)/failsafe-monitor.ppm
FAILSAFE_SHOT_REBOOT := --hmp-after "failsafe: F12 opens the monitor" \
    "sendkey f12;screendump $(FAILSAFE_SHOT);sendkey r;sendkey y"
FAILSAFE_WARNING := 9a3330

# Every enabled processor starts, runs its own timer and sees a remapping that
# a TLB shootdown announces; with maxcpus the MADT lists the processors the
# machine has room for, of which only the first few are enabled.
# The monitor's Reboot starts Hombre again without a machine reset, under
# OVMF and SeaBIOS, on one processor and four: the second kernel comes up as
# the first did. A disk put in DF0: from BOOT: before the restart is the one
# that boots after it, over the disk in the drive, and stays in DF0: through
# a second restart.
WARM_MARKERS := --absent "panic:" --after "warm: restart" "Hombre kernel booted" \
    "kernel heap ok" "warm: started by a restart" "startup: ended, returned 0"
WARM_SWAP_KEYS := "f12 tab ret ret down ret f12 f12 r y"
WARM_SWAP_MARKERS := --absent "panic:" --after "warm: restart" \
    "warm: DF0: test-disk2.dms" "volume: HombreTwo (OFS)" "Hombre second startup" \
    "startup: ended, returned 0"

# A laptop's sad disk, booted from a stick on EHCI with a PS/2 keyboard and
# no disk: the monitor's Reboot there restarts Hombre, and F12 opens the
# monitor again at the sad disk that follows.
WARM_SAD_REBOOT := $(WAIT_1S);sendkey f12;$(WAIT_1S);sendkey r;sendkey y

check-warm: $(WARM_IMAGE) $(WARM_IMAGE_BIOS) $(IMAGE_BIOS) $(TEST_DISK)
	for loader in "" --bios; do \
	    image=$(notdir $(WARM_IMAGE)); \
	    [ -z "$$loader" ] || image=$(notdir $(WARM_IMAGE_BIOS)); \
	    for cores in 1 4; do \
	        echo "check-warm: $${loader:-uefi}, $$cores cpus"; \
	        HOMBRE_BUILD=$(BUILD) tools/boot_check.sh $$loader --image $$image \
	            --smp $$cores --disk $(TEST_DISK) --keys "f12 r y" $(WARM_MARKERS) \
	            "smp: $$cores cpus online" || exit 1; \
	        HOMBRE_BUILD=$(BUILD) tools/boot_check.sh $$loader --image $$image \
	            --smp $$cores --disk $(TEST_DISK) --keys $(WARM_SWAP_KEYS) \
	            $(WARM_SWAP_MARKERS) || exit 1; \
	    done; \
	done
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --bios --machine pc --smp 2 --boot-usb-ehci \
	    --no-disk --hmp-after "disk: DF0: waiting for another disk" "$(WARM_SAD_REBOOT)" \
	    --hmp-after "disk: DF0: waiting for another disk" "$(WAIT_1S);sendkey f12" \
	    --absent "panic:" --after "warm: started by a restart" \
	    --after "disk: DF0: waiting for another disk" "monitor: open"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) --smp 4 \
	    --disk $(TEST_DISK) --keys $(WARM_SWAP_KEYS) \
	    --mouse-after "warm: started by a restart" \
	    --mouse "$(WAIT_4S);$(WAIT_4S);$(WAIT_4S);sendkey f12;$(MONITOR_STEP);sendkey r;$(MONITOR_STEP);sendkey y" \
	    --absent "panic:" --after "warm: restart" --after "warm: restart" \
	    "warm: started by a restart" "warm: DF0: test-disk2.dms" \
	    "volume: HombreTwo (OFS)" "Hombre second startup" "startup: ended, returned 0"

DESKTOP_CPU := Skylake-Client-noTSX-IBRS,-pdpe1gb,+invtsc

check-desktop: image image-bios image-stick $(TEST_DISK)
	$(BOOT_CHECK) --cpu $(DESKTOP_CPU) --memory 8G --smp 4 --no-ps2 --boot-usb \
	    --usb-device usb-mouse --disk $(TEST_DISK) --absent "panic:" \
	    "usable memory: 81" "acpi: 4 cpus, 4 enabled" "apic: x2apic" \
	    "apic: timer 1000 Hz" "smp: 4 cpus online" "usb: keyboard ready" \
	    "usb: mouse ready" "usb: xhci 1b36:000d version 1.00" \
	    "usb: port 5 high-speed 0627:0001 interfaces 1 (keyboard 1, mouse 0" \
	    "m68k: C:Version returned 0"
	$(BIOS_CHECK) --cpu $(DESKTOP_CPU) --memory 8G --smp 4 --no-ps2 --boot-usb \
	    --usb-device usb-mouse --disk $(TEST_DISK) --absent "panic:" \
	    "usable memory: 81" "apic: x2apic" "apic: timer 1000 Hz" "smp: 4 cpus online" \
	    "usb: keyboard ready" "usb: mouse ready" "m68k: C:Version returned 0"
	$(BOOT_CHECK) --no-pit --no-ps2 --usb-kbd --disk $(TEST_DISK) --absent "panic:" \
	    "kHz from hpet" "apic: timer 1000 Hz" "usb: keyboard ready" \
	    "usb: xhci 1b36:000d version 1.00" \
	    "usb: port 5 high-speed 0627:0001 interfaces 1 (keyboard 1, mouse 0" \
	    "m68k: C:Version returned 0"
	$(BOOT_CHECK) --no-pit --no-hpet --no-ps2 --usb-kbd --disk $(TEST_DISK) \
	    --absent "panic:" "acpi: no hpet" "kHz from pm timer" "apic: timer 1000 Hz" \
	    "usb: keyboard ready" "m68k: C:Version returned 0"
	$(BOOT_CHECK) --no-ps2 --usb-kbd --usb-device usb-kbd,id=kbd1 --no-startup \
	    --disk $(TEST_DISK) --keys "e c h o spc h i ret" "usb: keyboard ready" \
	    "shell: builtin echo returned 0"
	$(BOOT_CHECK) --usb-device usb-mouse --disk $(TEST_DISK) "ps2: keyboard ok" \
	    "usb: mouse ready" "usb: no keyboard found"
	$(BOOT_CHECK) --no-ps2 --usb-device usb-hub,bus=xhci.0,port=1 \
	    --usb-device usb-kbd,bus=xhci.0,port=1.1 --usb-device usb-mouse,bus=xhci.0,port=1.2 \
	    --disk $(TEST_DISK) --hmp-after "usb: keyboard ready" "sendkey f12" \
	    "usb: hub on port 5 with 8 ports" "usb: port 5.1 full-speed 0627:0001" \
	    "usb: keyboard ready" "usb: mouse ready" "monitor: open"
	$(BOOT_CHECK) --image hombre-stick.img --boot-usb --disk $(TEST_DISK) \
	    "Hombre loader" "m68k: C:Version returned 0"
	$(BIOS_CHECK) --image hombre-stick.img --boot-usb --disk $(TEST_DISK) \
	    "bios: " "m68k: C:Version returned 0"

check-smp: image image-fault5
	tools/boot_check.sh --no-disk --smp 1 --absent "panic:" "acpi: 1 cpus, 1 enabled" \
	    "smp: 1 cpus online" "smp: timers run on 1 cpus" "smp: tlb test ok" "halting"
	tools/boot_check.sh --no-disk --smp 2 --absent "panic:" "acpi: 2 cpus, 2 enabled" \
	    "smp: 2 cpus online" "smp: timers run on 2 cpus" "smp: tlb test ok" "halting"
	tools/boot_check.sh --no-disk --smp 4 --absent "panic:" "acpi: 4 cpus, 4 enabled" \
	    "smp: 4 cpus online" "smp: timers run on 4 cpus" "smp: tlb test ok" "halting"
	tools/boot_check.sh --no-disk --smp 8 --absent "panic:" "acpi: 8 cpus, 8 enabled" \
	    "smp: 8 cpus online" "smp: timers run on 8 cpus" "smp: tlb test ok" "halting"
	tools/boot_check.sh --no-disk --smp 4,maxcpus=8 --absent "did not start" \
	    --absent "panic:" "acpi: 8 cpus, 4 enabled" "smp: 4 cpus online" \
	    "smp: timers run on 4 cpus" "smp: tlb test ok" "halting"
	tools/boot_check.sh --no-disk --smp 4 --fault-test 5 $(FAILSAFE_REBOOT) $(SMP_FAULT_MARKERS)

# Tasks on four processors: two busy commands run at the same moment, each
# seeing the other count; a stress program's tasks keep their shared counters
# exact under Forbid, Disable, a semaphore, the inline FORBID and the DOS
# list's lock, wake each other and are removed, while the monitor, open beside
# them, takes the other processors out of use and gives them back. Then, with
# four commands that spin, the monitor's core column and its core toggle: all
# four processors run one each; told to use one, the first runs them all; and
# all again. The same holds once a command that keeps Forbid for a while lets
# go, though the toggle came while it forbade. While a program that another
# started with System() spins, the shell still reads its keys and runs a
# command. One started so under Forbid keeps the system's lock: the monitor
# ends it all the same, whether it runs on the monitor's processor, as the
# first one does, or may have gone on on another while it waited, as the second,
# and the shell goes on. A program starts 48 commands that all run at once, on
# four processors and on one, and the shell runs another command after them.
# The stress program runs again on 16 processors, on 32 and on 72, more than
# one word has bits for, and check-idle follows. That many may be more than
# the host has, which then holds some up for over a second: the watchdog
# telling of one fails only where the host's own count does not account for
# it.
MP_STRESS_WRONG := --absent "panic:" --absent "total wrong" \
                   --absent "signals wrong" --absent "removed task wrong"
MP_STRESS_ABSENT := $(MP_STRESS_WRONG) --absent "watchdog:"
MP_STRESS_MARKERS := "mpstress: forbid total ok" "mpstress: disable total ok" \
                     "mpstress: semaphore total ok" "mpstress: inline forbid total ok" \
                     "mpstress: dos list total ok" "mpstress: dos list under forbid total ok" \
                     "mpstress: bset lock total ok" \
                     "mpstress: signals ok" "mpstress: removed task stopped" \
                     "mpstress: done" "m68k: C:mpstress returned 0"
MP_TYPE_STRESS := sendkey m;sendkey p;sendkey s;sendkey t;sendkey r;sendkey e;sendkey s;sendkey s;sendkey ret
MP_TYPE_SPIN := r u n spc s p i n t e s t spc n ret
MP_TYPE_HOLD := sendkey r;sendkey u;sendkey n;sendkey spc;sendkey s;sendkey p;sendkey i;sendkey n;sendkey t;sendkey e;sendkey s;sendkey t;sendkey spc;sendkey t;sendkey ret
WAIT_1S := $(MONITOR_STEP);$(MONITOR_STEP)
WAIT_3S := $(WAIT_1S);$(WAIT_1S);$(WAIT_1S)
MP_TOGGLE := sendkey c;$(WAIT_1S)
MP_STRESS_MONITOR := sendkey f12;$(WAIT_1S);$(MP_TOGGLE);$(MP_TOGGLE);$(MP_TOGGLE);$(MP_TOGGLE);sendkey f12;$(MONITOR_STEP)
MP_ONE_AND_ALL := $(WAIT_1S);sendkey f12;$(WAIT_3S);sendkey c;$(WAIT_3S);sendkey c;$(WAIT_3S);sendkey f12;$(MONITOR_STEP)
MP_ONE_UNDER_FORBID := $(MP_TYPE_HOLD);$(WAIT_3S);sendkey f12;$(MONITOR_STEP);sendkey c;$(WAIT_4S);$(WAIT_4S);sendkey f12;$(MONITOR_STEP);sendkey f12;$(WAIT_3S)
# The monitor's End of the third task listed, once the window has had time to
# find the lock busy, and then a command.
MP_END_HELD := sendkey f12;$(WAIT_3S);sendkey down;$(MONITOR_STEP);sendkey down;$(MONITOR_STEP);sendkey down;$(MONITOR_STEP);sendkey k;$(MONITOR_STEP);sendkey y;$(WAIT_1S);sendkey f12;$(MONITOR_STEP);$(TYPE_VERSION);$(WAIT_3S)
MP_TYPE_LATER := sendkey r;sendkey u;sendkey n;sendkey spc;sendkey s;sendkey p;sendkey i;sendkey n;sendkey t;sendkey e;sendkey s;sendkey t;sendkey spc;sendkey d;sendkey ret
MP_HELD_ENDED := "spintest: spinning" "spintest: spinning" "exec: ending C:spintest" \
                 "exec: task C:spintest ended with Stopped" "dos: CLI 2 ended" \
                 "m68k: C:version returned 0"

check-mp: image $(TEST_DISK)
	tools/boot_check.sh --smp 4 --disk $(TEST_DISK) \
	    --keys "r u n spc m p b u s y spc a ret r u n spc m p b u s y spc b ret" \
	    --mouse-after "mpbusy: B ran alongside A" \
	    --mouse "$(MONITOR_STEP);$(MP_TYPE_STRESS);$(MP_STRESS_MONITOR)" \
	    $(MP_STRESS_ABSENT) --absent "never ran alongside" \
	    "acpi: 4 cpus, 4 enabled" "smp: 4 cpus run tasks" \
	    "mpbusy: A ran alongside B" "mpbusy: B ran alongside A" \
	    $(MP_STRESS_MARKERS) "monitor: lock taken " "monitor: closed" \
	    "exec: tasks run on core 0 only" "exec: tasks run on all cores" \
	    "dos: CLI 2 ended, returned 0" "dos: CLI 3 ended, returned 0"
	tools/boot_check.sh --smp 4 --disk $(TEST_DISK) \
	    --keys "$(MP_TYPE_SPIN) $(MP_TYPE_SPIN) $(MP_TYPE_SPIN) $(MP_TYPE_SPIN)" \
	    --mouse-after "spintest: spinning" \
	    --mouse "$(MP_ONE_AND_ALL);$(MP_ONE_UNDER_FORBID)" \
	    --absent "panic:" --absent "watchdog:" --absent "monitor: request dropped" \
	    "smp: 4 cpus run tasks" "monitor: core load " \
	    "monitor: task C:spintest core 0 cpu " "monitor: task C:spintest core 1 cpu " \
	    "monitor: task C:spintest core 2 cpu " "monitor: task C:spintest core 3 cpu " \
	    "monitor: task C:spintest core (0) cpu " "spintest: permitted"
	bash tools/log_order.sh build/serial.log \
	    "monitor: tasks on all cores" "monitor: 4 of 4 cores run tasks: 0 1 2 3" \
	    "exec: tasks run on core 0 only" "monitor: tasks on core 0 only" \
	    "monitor: 1 of 4 cores run tasks: 0" "exec: tasks run on all cores" \
	    "monitor: tasks on all cores" "monitor: 4 of 4 cores run tasks: 0 1 2 3" \
	    "spintest: forbidding" "exec: tasks run on core 0 only" "spintest: permitted" \
	    "monitor: tasks on core 0 only" "monitor: 1 of 4 cores run tasks: 0"
	tools/boot_check.sh --smp 4 --disk $(TEST_DISK) \
	    --keys "r u n spc s p i n t e s t spc s ret" \
	    --mouse-after "spintest: spinning" --mouse "$(WAIT_3S);$(TYPE_VERSION)" \
	    --absent "panic:" --absent "watchdog:" --absent "dos: CLI 2 ended" \
	    "smp: 4 cpus run tasks" "shell: line: version" "m68k: C:version returned 0"
	bash tools/log_order.sh build/serial.log "spintest: spinning" \
	    "spintest: spinning" "shell: line: version" "m68k: C:version returned 0"
	tools/boot_check.sh --smp 4 --disk $(TEST_DISK) \
	    --keys "r u n spc s p i n t e s t spc f ret" \
	    --mouse-after "spintest: spinning" \
	    --mouse "$(WAIT_3S);$(MP_END_HELD);$(MP_TYPE_LATER);$(WAIT_4S);$(MP_END_HELD)" \
	    --absent "panic:" --absent "watchdog:" --absent "exec: cannot end" \
	    "smp: 4 cpus run tasks" $(MP_HELD_ENDED)
	bash tools/log_order.sh build/serial.log $(MP_HELD_ENDED) $(MP_HELD_ENDED)
	for cores in 4 1; do \
	    tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --keys "m a n y t e s t ret" \
	        --mouse-after "m68k: C:manytest returned 0" --mouse "$(TYPE_VERSION)" \
	        --absent "panic:" --absent "watchdog:" --absent "no memory" \
	        "manytest: 48 commands run at once" "manytest: all of them ended" \
	        "dos: CLI 2 ended, returned 0" "dos: CLI 49 ended, returned 0" \
	        "m68k: C:version returned 0" || exit 1; \
	done
	for cores in 16 32 72; do \
	    tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) --timeout 180 \
	        --host-waits build/host-waits \
	        --keys "m p s t r e s s ret" $(MP_STRESS_WRONG) \
	        "smp: $$cores cpus run tasks" $(MP_STRESS_MARKERS) && \
	    python3 -I tools/host_waits.py held build/serial.log build/host-waits || exit 1; \
	done
	$(MAKE) --no-print-directory check-idle
	$(MAKE) --no-print-directory check-wait-halts

# A machine that idles at the shell's prompt takes the system's lock little
# more often than for the first processor's tick, however many processors it
# has: the monitor, opened twice some seconds apart, tells how often it was
# taken.
MP_IDLE := $(WAIT_3S);sendkey f12;$(MONITOR_STEP);sendkey f12;$(WAIT_4S);$(WAIT_4S);sendkey f12;$(MONITOR_STEP);sendkey f12;$(MONITOR_STEP);$(TYPE_VERSION)
MP_IDLE_TAKES := 2500

check-idle: image $(TEST_DISK)
	for cores in 4 16; do \
	    tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --mouse-after "shell: ready" --mouse "$(MP_IDLE)" \
	        --absent "panic:" --absent "watchdog:" \
	        "smp: $$cores cpus run tasks" "monitor: closed" \
	        "m68k: C:version returned 0" && \
	    bash tools/lock_rate.sh build/serial.log $(MP_IDLE_TAKES) || exit 1; \
	done

# Runs copperbars from the shell on one and four processors: the chip set's
# display shows its bars, two screendumps a quarter of a second apart differ
# as the bars move, and a click gives the shell back, drawn anew, with the
# program returning 0. Its display window fits an NTSC frame, and the PAL
# machine stays PAL. One more boot runs copperbars with the ntsc argument,
# whose write of 0 to BEAMCON0 picks NTSC, and gives the shell back with
# the system's standard restored. One runs it with the off argument, which
# stops the copper for some frames: the front screen comes back only once,
# when the program ends. The last runs it with the write argument: writes
# where there is no memory are lost while it has the display, and end it
# with a bus error once it has given the display back.
COPPER_SHOTS := $(BUILD)/copperbars
COPPER_RUN := screendump $(COPPER_SHOTS)-1.ppm;$(MONITOR_STEP);screendump $(COPPER_SHOTS)-2.ppm;mouse_button 1;mouse_button 0;$(MONITOR_STEP);$(MONITOR_STEP);screendump $(COPPER_SHOTS)-3.ppm

check-copper: image $(TEST_DISK)
	for cores in 1 4; do \
	    rm -f $(COPPER_SHOTS)-1.ppm $(COPPER_SHOTS)-2.ppm $(COPPER_SHOTS)-3.ppm && \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --keys "c o p p e r b a r s ret" \
	        --mouse-after "display: chip set shown" --mouse "$(COPPER_RUN)" \
	        --absent "panic:" --absent "display: program picked" \
	        --absent "display: program's window picked PAL" \
	        "display: chip set shown" "display: front screen back" \
	        "m68k: C:copperbars returned 0" && \
	    ! cmp -s $(COPPER_SHOTS)-1.ppm $(COPPER_SHOTS)-2.ppm && \
	    ! cmp -s $(COPPER_SHOTS)-2.ppm $(COPPER_SHOTS)-3.ppm || exit 1; \
	done
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --disk $(TEST_DISK) \
	    --keys "c o p p e r b a r s spc n t s c ret" \
	    --mouse-after "display: program picked NTSC" \
	    --mouse "mouse_button 1;mouse_button 0;$(MONITOR_STEP);$(MONITOR_STEP)" \
	    --absent "panic:" \
	    "display: program picked NTSC" \
	    "display: system video standard back" \
	    "m68k: C:copperbars returned 0"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --disk $(TEST_DISK) \
	    --keys "c o p p e r b a r s spc o ret" \
	    --mouse-after "display: chip set shown" \
	    --mouse "$(WAIT_3S);mouse_button 1;mouse_button 0;$(MONITOR_STEP);$(MONITOR_STEP)" \
	    --absent "panic:" "display: front screen back" \
	    "m68k: C:copperbars returned 0"
	test "$$(grep -c 'display: front screen back' $(BUILD)/serial.log)" = 1
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --disk $(TEST_DISK) \
	    --keys "c o p p e r b a r s spc w ret" \
	    --mouse-after "m68k: write to \$$f0000000 lost" \
	    --mouse "$(WAIT_3S);mouse_button 1;mouse_button 0;$(MONITOR_STEP);$(MONITOR_STEP)" \
	    --absent "panic:" "display: front screen back" \
	    "dos: C:copperbars ended with BusError"
	test "$$(grep -c 'm68k: write to' $(BUILD)/serial.log)" = 1

# Runs viewtest from the shell on one and four processors: the View it makes
# with graphics.library shows, two screendumps differ as its stripes scroll,
# the lower ViewPort's user copper gradient shows 30 alternating stripes
# (tools/ppm_stripes.py), it is not paced as a program that takes the chips
# over is, and a click gives the shell back. With the leave argument it ends
# with its View shown, and the display comes back by itself.
VIEW_SHOTS := $(BUILD)/viewtest
VIEW_RUN := screendump $(VIEW_SHOTS)-1.ppm;$(MONITOR_STEP);screendump $(VIEW_SHOTS)-2.ppm;mouse_button 1;mouse_button 0;$(MONITOR_STEP);$(MONITOR_STEP);screendump $(VIEW_SHOTS)-3.ppm

check-view: image $(TEST_DISK)
	for cores in 1 4; do \
	    rm -f $(VIEW_SHOTS)-1.ppm $(VIEW_SHOTS)-2.ppm $(VIEW_SHOTS)-3.ppm && \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --res 640x512 --keys "v i e w t e s t ret" \
	        --mouse-after "display: chip set shown" --mouse "$(VIEW_RUN)" \
	        --absent "panic:" --absent "m68k: paced" \
	        --absent "display: copper given back for an ended program" \
	        "display: chip set shown" "display: front screen back" \
	        "m68k: C:viewtest returned 0" && \
	    ! cmp -s $(VIEW_SHOTS)-1.ppm $(VIEW_SHOTS)-2.ppm && \
	    ! cmp -s $(VIEW_SHOTS)-2.ppm $(VIEW_SHOTS)-3.ppm && \
	    python3 -I tools/ppm_stripes.py $(VIEW_SHOTS)-1.ppm 30 && \
	    python3 -I tools/ppm_stripes.py $(VIEW_SHOTS)-2.ppm 30 || exit 1; \
	done
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --disk $(TEST_DISK) \
	    --keys "v i e w t e s t spc l ret" --absent "panic:" \
	    "display: chip set shown" "m68k: C:viewtest returned 0" \
	    "display: copper given back for an ended program" "display: front screen back"

# Runs lacedtest from the shell on one and four processors: a 640x512 PAL
# High Res Laced screen whose user copper list the table cannot hold, then
# the same single-pixel horizontal lines on odd rows as an own laced View
# through LoadView. Screendumps check the lines of both, and the display
# comes back when the program ends.
LACED_SHOTS := $(BUILD)/lacedtest
LACED_PIXELS := FFFFFF@10,1 000000@10,0 FFFFFF@630,1 000000@630,0 \
                FFFFFF@10,255 000000@10,254 FFFFFF@630,255 000000@630,254 \
                FFFFFF@10,511 000000@10,510 FFFFFF@630,511 000000@630,510

check-laced: image $(TEST_DISK)
	for cores in 1 4; do \
	    rm -f $(LACED_SHOTS)-1.ppm $(LACED_SHOTS)-2.ppm && \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --res 640x512 --keys "l a c e d t e s t ret" \
	        --hmp-after "lacedtest: screen" "screendump $(LACED_SHOTS)-1.ppm;sendkey ret" \
	        --hmp-after "lacedtest: view" "screendump $(LACED_SHOTS)-2.ppm;sendkey ret" \
	        --absent "panic:" --absent "lacedtest: failed" \
	        "display: chip set shown" "display: front screen back" \
	        "lacedtest: screen" "lacedtest: view" \
	        "m68k: C:lacedtest returned 0" && \
	    python3 -I tools/ppm_colours.py $(LACED_SHOTS)-1.ppm $(LACED_PIXELS) && \
	    python3 -I tools/ppm_colours.py $(LACED_SHOTS)-2.ppm $(LACED_PIXELS) || exit 1; \
	done

# Runs dualtest from the shell on one and four processors: a quiet PAL Low
# Res depth 2 screen shows two playfields, then scrolls them apart and then
# shows them as an own View. Screendumps check where only playfield 1, only
# playfield 2, both with playfield 1 in front, and neither show, at pixels
# whose colours change with the scroll (tools/ppm_colours.py).
DUAL_SHOTS := $(BUILD)/dualtest
DUAL_FIRST := FF0000@72,136 FF00FF@88,136 0000FF@72,152 000000@88,152
DUAL_SCROLLED := FFFF00@72,136 000000@88,136 00FF00@72,152 0000FF@88,152

check-dualpf: image $(TEST_DISK)
	for cores in 1 4; do \
	    rm -f $(DUAL_SHOTS)-1.ppm $(DUAL_SHOTS)-2.ppm $(DUAL_SHOTS)-3.ppm && \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --res 640x512 --keys "d u a l t e s t ret" \
	        --hmp-after "dualtest: first" "screendump $(DUAL_SHOTS)-1.ppm;sendkey ret" \
	        --hmp-after "dualtest: scrolled" "screendump $(DUAL_SHOTS)-2.ppm;sendkey ret" \
	        --hmp-after "dualtest: view" "screendump $(DUAL_SHOTS)-3.ppm;sendkey ret" \
	        --absent "panic:" --absent "dualtest: failed" \
	        "display: chip set shown" "display: front screen back" \
	        "dualtest: first" "dualtest: scrolled" "dualtest: view" \
	        "m68k: C:dualtest returned 0" && \
	    python3 -I tools/ppm_colours.py $(DUAL_SHOTS)-1.ppm $(DUAL_FIRST) && \
	    python3 -I tools/ppm_colours.py $(DUAL_SHOTS)-2.ppm $(DUAL_SCROLLED) && \
	    python3 -I tools/ppm_colours.py $(DUAL_SHOTS)-3.ppm $(DUAL_SCROLLED) || exit 1; \
	done

# Runs ucoptest from the shell on one and four processors: the screen it
# opens shows a user copper gradient in four 64-line colour bands, and a
# screendump shows red, green, blue and yellow at a row of each band
# (tools/ppm_colours.py). A Return after it closes the screen.
UCOP_SHOT := $(BUILD)/ucoptest

check-ucop: image $(TEST_DISK)
	for cores in 1 4; do \
	    rm -f $(UCOP_SHOT).ppm && \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --res 640x512 --keys "u c o p t e s t ret" \
	        --hmp-after "ucoptest: gradient" "screendump $(UCOP_SHOT).ppm;sendkey ret" \
	        --absent "panic:" --absent "ucoptest: failed" \
	        "ucoptest: gradient" "m68k: C:ucoptest returned 0" && \
	    python3 -I tools/ppm_colours.py $(UCOP_SHOT).ppm \
	        FF0000@100,32 00FF00@100,160 0000FF@100,288 FFFF00@100,416 || exit 1; \
	done

# Runs ucopfull from the shell on one and four processors: a full user
# copper list scrolls the bars from line 64, repeats rows with BPL1MOD from
# line 128 and changes colour 0 at mid-line from line 192. The screendump
# checks the bars of each band, the rows repeated and the mid-line colour,
# and closing the screen gives the front screen back.
UCOPFULL_SHOT := $(BUILD)/ucopfull

check-ucop-full: image $(TEST_DISK)
	for cores in 1 4; do \
	    rm -f $(UCOPFULL_SHOT).ppm && \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --res 640x512 --keys "u c o p f u l l ret" \
	        --hmp-after "ucopfull: shown" "screendump $(UCOPFULL_SHOT).ppm;sendkey ret" \
	        --absent "panic:" --absent "ucopfull: failed" \
	        "ucopfull: shown" "display: front screen back" \
	        "m68k: C:ucopfull returned 0" && \
	    python3 -I tools/ppm_colours.py $(UCOPFULL_SHOT).ppm \
	        FFFFFF@10,100 000000@40,100 000000@10,200 FFFFFF@40,200 \
	        000000@10,320 FFFFFF@40,320 000000@60,384 FF0000@190,384 \
	        FF0000@10,416 FFFFFF@40,416 FF0000@10,500 FFFFFF@40,500 || exit 1; \
	done

# Runs ucopdeep from the shell on one and four processors for each of its
# arguments: a deep 800x600 screen in 8, 16 or 24 bits, or a 640x512 PAL
# High Res Laced screen. Each changes colour 1 at line 100, scrolls from
# line 200, repeats rows with the modulo from line 250 and changes colour
# 0 at mid-line on line 400; the second list changes colour 1 to blue.
# Two screendumps check the picture and that the second shows all rows of
# each laced line.
UCOPDEEP_SHOTS := $(BUILD)/ucopdeep
PPM_SIZE = python3 -I -c 'import sys; sys.path.insert(0, "tools"); import ppm_colours; w, h, _ = ppm_colours.read_header(open(sys.argv[1], "rb").read()); raise SystemExit(0 if (w, h) == (int(sys.argv[2]), int(sys.argv[3])) else 1)'

check-ucop-deep: image $(TEST_DISK)
	for cores in 1 4; do \
	    for arg in 8 16 24 l; do \
	        case $$arg in \
	            8) argkeys="8"; res=800x600; width=800; height=600;; \
	            16) argkeys="1 6"; res=800x600; width=800; height=600;; \
	            24) argkeys="2 4"; res=800x600; width=800; height=600;; \
	            l) argkeys="l"; res=640x512; width=640; height=512;; \
	        esac; \
	        case $$arg in \
	            l) first="FFFFFF@10,50 000000@60,50 FFFFFF@60,21 000000@60,20 00FF00@10,150 000000@60,150 000000@10,220 00FF00@40,220 000000@75,220 000000@80,400 FF0000@160,400 FF0000@10,500 00FF00@40,500 FF0000@75,500";; \
	            *) first="FFFFFF@10,50 000000@60,50 FFFFFF@60,21 000000@60,20 00FF00@10,150 000000@60,150 000000@10,220 00FF00@40,220 000000@80,220 000000@160,400 FF0000@240,400 FF0000@10,500 00FF00@40,500 FF0000@80,500";; \
	        esac; \
	        second=$$(printf '%s\n' "$$first" | sed 's/00FF00/0000FF/g') && \
	        rm -f $(UCOPDEEP_SHOTS)-1.ppm $(UCOPDEEP_SHOTS)-2.ppm && \
	        HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	            --res $$res --keys "u c o p d e e p spc $$argkeys ret" \
	            --hmp-after "ucopdeep: shown" "screendump $(UCOPDEEP_SHOTS)-1.ppm;sendkey ret" \
	            --hmp-after "ucopdeep: changed" "screendump $(UCOPDEEP_SHOTS)-2.ppm;sendkey ret" \
	            --absent "panic:" --absent "ucopdeep: failed" \
	            --absent "display: chip set shown" \
	            "ucopdeep: shown" "ucopdeep: changed" \
	            "m68k: C:ucopdeep returned 0" && \
	        $(PPM_SIZE) $(UCOPDEEP_SHOTS)-1.ppm $$width $$height && \
	        $(PPM_SIZE) $(UCOPDEEP_SHOTS)-2.ppm $$width $$height && \
	        python3 -I tools/ppm_colours.py $(UCOPDEEP_SHOTS)-1.ppm $$first && \
	        python3 -I tools/ppm_colours.py $(UCOPDEEP_SHOTS)-2.ppm $$second || exit 1; \
	    done; \
	done

# Holds X down for a second and a half in the shell, on a PS/2 and on a USB
# keyboard, and enters the line once the key is up: it has to hold the
# repeats, and no more of them than the time gives.
KEY_REPEAT_RUN := sendkey x 1500;$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_STEP);sendkey ret

check-key-repeat: image $(TEST_DISK)
	for keyboard in "" --usb-kbd; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh $$keyboard --disk $(TEST_DISK) \
	        --hmp-after "shell: ready" "$(KEY_REPEAT_RUN)" \
	        --absent "panic:" --absent "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx" \
	        "xxxxxxxxxxxx" || exit 1; \
	done

# Runs copperirq from the shell on one and four processors: its copper list
# raises an interrupt every line and the program's own handler edits the
# next pass, so the copper has to wait for the handler. Two screendumps
# have to show the lines alternate red and blue, green and yellow as
# listed (tools/ppm_stripes.py), and a click gives the shell back with the
# program returning 0.
COPPERIRQ_SHOTS := $(BUILD)/copperirq
COPPERIRQ_RUN := screendump $(COPPERIRQ_SHOTS)-1.ppm;$(MONITOR_STEP);screendump $(COPPERIRQ_SHOTS)-2.ppm;mouse_button 1;mouse_button 0;$(MONITOR_STEP);$(MONITOR_STEP)

check-copperirq: image $(TEST_DISK)
	for cores in 1 4; do \
	    rm -f $(COPPERIRQ_SHOTS)-1.ppm $(COPPERIRQ_SHOTS)-2.ppm && \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --res 640x512 --keys "c o p p e r i r q ret" \
	        --mouse-after "display: chip set shown" --mouse "$(COPPERIRQ_RUN)" \
	        --absent "panic:" \
	        "display: chip set shown" "display: front screen back" \
	        "m68k: C:copperirq returned 0" && \
	    python3 -I tools/ppm_stripes.py $(COPPERIRQ_SHOTS)-1.ppm 100 && \
	    python3 -I tools/ppm_stripes.py $(COPPERIRQ_SHOTS)-2.ppm 100 || exit 1; \
	done

# Runs loftest from the shell on one and four processors: a COPER server
# signals it to write three colour bands into LOFlist, a screen switch in
# each direction shows the bands, the Workbench and the bands again. A click
# writes the system's end to LOFlist and then COP2LC, which shows the screen's
# own magenta and yellow, and a second one ends the program with 0.
LOFLIST_SHOTS := $(BUILD)/loflist
LOFLIST_RUN := $(MONITOR_STEP);screendump $(LOFLIST_SHOTS)-1.ppm;sendkey meta_l-m;$(MONITOR_STEP);screendump $(LOFLIST_SHOTS)-2.ppm;sendkey meta_l-m;$(MONITOR_STEP);screendump $(LOFLIST_SHOTS)-3.ppm;mouse_button 1;mouse_button 0;$(MONITOR_STEP);screendump $(LOFLIST_SHOTS)-4.ppm;mouse_button 1;mouse_button 0;$(MONITOR_STEP);$(MONITOR_STEP)

check-loflist: image $(TEST_DISK)
	for cores in 1 4; do \
	    rm -f $(LOFLIST_SHOTS)-1.ppm $(LOFLIST_SHOTS)-2.ppm $(LOFLIST_SHOTS)-3.ppm $(LOFLIST_SHOTS)-4.ppm && \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --res 640x512 --keys "l o f t e s t spc ret" \
	        --mouse-after "display: chip set shown" --mouse "$(LOFLIST_RUN)" \
	        --absent "panic:" \
	        "display: chip set shown" "display: front screen back" \
	        "m68k: C:loftest returned 0" && \
	    python3 -I tools/ppm_colours.py $(LOFLIST_SHOTS)-1.ppm \
	        FF0000@100,80 00FF00@100,240 0000FF@100,400 && \
	    python3 -I tools/ppm_colours.py $(LOFLIST_SHOTS)-3.ppm \
	        FF0000@100,80 00FF00@100,240 0000FF@100,400 && \
	    python3 -I tools/ppm_colours.py $(LOFLIST_SHOTS)-4.ppm \
	        FF00FF@100,80 FF00FF@100,240 FFFF00@100,400 && \
	    ! cmp -s $(LOFLIST_SHOTS)-1.ppm $(LOFLIST_SHOTS)-2.ppm && \
	    ! cmp -s $(LOFLIST_SHOTS)-2.ppm $(LOFLIST_SHOTS)-3.ppm || exit 1; \
	done

# Boots the boot disk of tools/m68k/fetchslots.s on AGA chips: bands of
# copper MOVEs to COLOR00 beside the plane fetch of 23 display modes, wide
# fetches among them. tools/fetch_slots.py reads the edges off a screendump
# and compares them with tests/fixtures/fetch_slots.txt, which an A1200 in
# FS-UAE gave (fetch_slots.py capture). The boot block never ends, so the
# first chipset line after the screendump ends the boot.
FETCH_SLOTS_DISK  := $(BUILD)/fetchslots.adf
FETCH_SLOTS_PREFS := $(BUILD)/fetch-slots-hardware.prefs
FETCH_SLOTS_HDF   := $(BUILD)/fetch-slots-prefs.hdf
FETCH_SLOTS_SHOT  := $(BUILD)/fetchslots.ppm

$(FETCH_SLOTS_DISK): tools/m68k/fetchslots.s tools/fetch_slots.py
	@mkdir -p $(@D)
	python3 -I tools/fetch_slots.py disk $@

$(FETCH_SLOTS_PREFS):
	@mkdir -p $(@D)
	printf 'chipset=aga\n' > $@

$(FETCH_SLOTS_HDF): $(MKHDF) $(FETCH_SLOTS_PREFS)
	$(MKHDF) --empty FFS Work \
	    --add DH0:Prefs/Env-Archive/Sys/hardware.prefs=$(FETCH_SLOTS_PREFS) $@

check-fetch-slots: image $(FETCH_SLOTS_DISK) $(FETCH_SLOTS_HDF)
	rm -f $(FETCH_SLOTS_SHOT)
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --disk $(FETCH_SLOTS_DISK) \
	    --hdf $(FETCH_SLOTS_HDF) --res 640x512 \
	    --hmp-after "display: chip set shown" \
	    "$(MONITOR_STEP);$(MONITOR_STEP);screendump $(FETCH_SLOTS_SHOT)" \
	    --absent "panic:" --after "display: chip set shown" "chipset: frames"
	grep -qF "m68k: chip set AGA" $(BUILD)/serial.log
	python3 -I tools/fetch_slots.py check $(FETCH_SLOTS_SHOT)

# Runs vblwait from the shell on one and four processors: while it holds
# the display and Forbid, its wait loops halt their core, and two chipset
# lines after the first two show the core halted at least half the time:
# core 0 where it is the only one, and another where there are more.
# A click ends it and gives the shell the display back. It looks at the
# button once a turn, and waits a frame more for each line of the beam it
# misses on a busy host, so the button stays down for some turns.
check-wait-halts: image $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --host-waits $(BUILD)/host-waits --keys "v b l w a i t ret" \
	        --mouse-after "display: chip set shown" \
	        --mouse "$(WAIT_4S);$(WAIT_4S);mouse_button 1;$(WAIT_3S);mouse_button 0;$(MONITOR_STEP);$(MONITOR_STEP)" \
	        --absent "panic:" \
	        "display: chip set shown" "display: front screen back" \
	        "m68k: C:vblwait returned 0" && \
	    bash tools/check_wait_halts.sh $(BUILD)/serial.log $$cores \
	        $(BUILD)/host-waits || exit 1; \
	done

# Runs spritetest from the shell on one and four processors: the chip set's
# display shows its magenta sprite and yellow attached pair, two screendumps
# differ as they move, and a click gives the shell back with the program
# returning 0.
SPRITE_SHOTS := $(BUILD)/spritetest
SPRITE_RUN := screendump $(SPRITE_SHOTS)-1.ppm;screendump $(SPRITE_SHOTS)-2.ppm;mouse_button 1;mouse_button 0;$(MONITOR_STEP);$(MONITOR_STEP)

check-sprites: image $(TEST_DISK)
	for cores in 1 4; do \
	    rm -f $(SPRITE_SHOTS)-1.ppm $(SPRITE_SHOTS)-2.ppm && \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --keys "s p r i t e t e s t ret" \
	        --mouse-after "display: chip set shown" --mouse "$(SPRITE_RUN)" \
	        --absent "panic:" \
	        "display: chip set shown" "display: front screen back" \
	        "m68k: C:spritetest returned 0" && \
	    python3 -I tools/ppm_colours.py $(SPRITE_SHOTS)-1.ppm FF00FF FFFF00 && \
	    ! cmp -s $(SPRITE_SHOTS)-1.ppm $(SPRITE_SHOTS)-2.ppm || exit 1; \
	done

# Runs screentest on one and four processors, in an Amiga mode and in an
# RTG mode: the front screen moved 200 rows down shows the red screen
# behind above its blue, and after 20 swaps of its two buffers it shows
# the green it was filled with last. The program waits for a Return key
# after each of the two prints, sent once the screendump before it is
# done, so the picture held is the one each dump needs.
SCREENS_SHOTS := $(BUILD)/screentest

check-screens: image $(TEST_DISK)
	for cores in 1 4; do \
	    for keys in "s c r e e n t e s t spc h ret" "s c r e e n t e s t spc r t g h ret"; do \
	        rm -f $(SCREENS_SHOTS)-1.ppm $(SCREENS_SHOTS)-2.ppm && \
	        HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	            --keys "$$keys" \
	            --hmp-after "screentest: moved to 200" "screendump $(SCREENS_SHOTS)-1.ppm;sendkey ret" \
	            --hmp-after "screentest: swapped 20" "screendump $(SCREENS_SHOTS)-2.ppm;sendkey ret" \
	            --absent "panic:" \
	            "screentest: moved to 200" "screentest: swapped 20" \
	            "screentest: back to 0" "m68k: C:screentest returned 0" && \
	        python3 -I tools/ppm_colours.py $(SCREENS_SHOTS)-1.ppm FF0000 0000FF && \
	        python3 -I tools/ppm_colours.py $(SCREENS_SHOTS)-2.ppm FF0000 00FF00 || exit 1; \
	    done; \
	done

# Runs reactiontest: the pointer turns the page, uses the button of the
# second one, pulls the window larger and ends the program with Quit.
REACTION_SHOTS := $(BUILD)/reactiontest
REACTION_MOUSE := mouse_move -92 -17;mouse_button 1;mouse_button 0;$(MONITOR_STEP);\
    mouse_move 70 -20;mouse_button 1;mouse_button 0;$(MONITOR_STEP);\
    mouse_move 162 26;mouse_button 1;mouse_move 60 30;mouse_button 0

check-reaction: image $(TEST_DISK)
	rm -f $(REACTION_SHOTS)-1.ppm $(REACTION_SHOTS)-2.ppm
	HOMBRE_BUILD=$(BUILD) $(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "r e a c t i o n t e s t ret" \
	    --hmp-after "reactiontest: ready" "screendump $(REACTION_SHOTS)-1.ppm" \
	    --mouse-after "reactiontest: ready" --mouse "$(REACTION_MOUSE)" \
	    --hmp-after "reactiontest: new size" "$(MONITOR_STEP);screendump $(REACTION_SHOTS)-2.ppm;mouse_move -100 -6;mouse_button 1;mouse_button 0" \
	    --absent "panic:" --absent "reactiontest: failed" \
	    "reactiontest: button 5" "reactiontest: page 1" "reactiontest: button 4" \
	    "reactiontest: new size" "reactiontest: button 6" "reactiontest: closed" \
	    "m68k: C:reactiontest returned 0"

# Runs formtest: a text is typed, copied and pasted into the second string,
# the level, the box and both choosers are changed with the keys, and with
# the pointer a row of the first chooser is dragged to, a radio button is
# clicked and Quit ends the program.
FORM_SHOTS := $(BUILD)/formtest
FORM_KEYS := sendkey n;sendkey a;sendkey b;sendkey c;sendkey ret;$(MONITOR_STEP);\
    sendkey n;sendkey meta_r-a;sendkey meta_r-c;sendkey tab;sendkey meta_r-v;\
    $(MONITOR_STEP);$(MONITOR_STEP);sendkey ret;$(MONITOR_STEP);\
    sendkey l;sendkey meta_r-a;sendkey 7;sendkey 5;sendkey ret;$(MONITOR_STEP);\
    sendkey t;$(MONITOR_STEP);sendkey m;$(MONITOR_STEP);\
    sendkey a;$(MONITOR_STEP);sendkey down;screendump $(FORM_SHOTS)-1.ppm;sendkey ret;\
    $(MONITOR_STEP)
FORM_MOUSE := mouse_move -40 -74;mouse_button 1;$(MONITOR_STEP);mouse_move 0 17;\
    $(MONITOR_STEP);screendump $(FORM_SHOTS)-2.ppm;mouse_button 0;$(MONITOR_STEP);\
    mouse_move -18 -28;mouse_button 1;mouse_button 0;$(MONITOR_STEP);\
    mouse_move 38 39;mouse_button 1;mouse_button 0

check-form: image $(TEST_DISK)
	rm -f $(FORM_SHOTS)-1.ppm $(FORM_SHOTS)-2.ppm
	HOMBRE_BUILD=$(BUILD) $(BOOT_CHECK) --disk $(TEST_DISK) \
	    --keys "f o r m t e s t ret" \
	    --mouse-after "formtest: ready" --mouse "$(FORM_KEYS);$(FORM_MOUSE)" \
	    --absent "panic:" --absent "formtest: failed" \
	    "formtest: text abc" "formtest: gadget 2 code 0" "formtest: gadget 3 code 75" \
	    "formtest: gadget 4 code 1" "formtest: gadget 6 code 1" "formtest: gadget 7 code 1" \
	    "formtest: gadget 6 code 3" "formtest: gadget 5 code 1" \
	    "formtest: gadget 8 code" "formtest: closed" "m68k: C:formtest returned 0"

# Runs formtest from the test disk beside a Workbench 3.1 disk, whose
# clipboard.device holds the clip: the text the program wrote there is
# pasted with Amiga-V, and the program reads the text Amiga-C put there.
FORM_CLIP_KEYS := sendkey n;sendkey meta_r-v;$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_STEP);\
    sendkey ret;$(MONITOR_STEP);sendkey n;sendkey meta_r-a;sendkey a;sendkey b;sendkey c;\
    sendkey meta_r-a;sendkey meta_r-c;$(MONITOR_STEP);$(MONITOR_STEP);$(MONITOR_STEP);\
    sendkey ret;$(MONITOR_STEP);sendkey q

ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-form-clip: image $(TEST_DISK) $(ADFTOOL)
	$(CHECK_DISK) DISK $(WB31_DISK) C/Assign Devs/clipboard.device
	HOMBRE_BUILD=$(BUILD) $(BOOT_CHECK) --no-startup --disk "$$DISK" --disk1 $(TEST_DISK) \
	    --keys "a s s i g n spc c l i p s shift-dot spc r a m shift-dot c l i p b o a r d s ret h o m b r e t e s t shift-dot c shift-7 f o r m t e s t ret" \
	    --mouse-after "formtest: ready" --mouse "$(FORM_CLIP_KEYS)" \
	    --absent "panic:" --absent "formtest: failed" --absent "exec: no device" \
	    --absent "exec: FreeMem of" \
	    "formtest: clip written" "formtest: text Clipped" "formtest: text abc" \
	    "formtest: clip abc" "formtest returned 0"
else
check-form-clip:
	@echo "set DISK=<path to a Workbench 3.1 .dms or .adf>" >&2; exit 1
endif

# Runs listtest: the pointer uses the bar, sorts the rows the other way by a
# click on their title, clicks a row twice, holds the scroller's arrow and
# ends the program with the bar's Quit. With a Workbench 3.1 disk in DISK,
# check-listtest-picture runs it where that disk's datatypes.library reads
# the picture of the bar and the rows; its colours must be on the screen.
LISTTEST_ABSENT := --absent "panic:" --absent "listtest: failed" --absent "unimplemented LVO" \
                   --absent "exec: FreeMem of"
LISTTEST_CLICK  := mouse_button 1;mouse_button 0
LISTTEST_MOUSE  := mouse_move -103 -116;$(LISTTEST_CLICK);$(MONITOR_STEP);\
    mouse_move -17 16;$(LISTTEST_CLICK);$(MONITOR_STEP);\
    mouse_move 0 26;$(LISTTEST_CLICK);$(LISTTEST_CLICK);$(MONITOR_STEP);\
    mouse_move 121 55;mouse_move 121 56;mouse_button 1;$(MONITOR_STEP);mouse_button 0;\
    $(MONITOR_STEP);screendump $(LISTTEST_SHOTS)-1.ppm;\
    mouse_move -92 -76;mouse_move -92 -77;$(LISTTEST_CLICK)

check-listtest: image $(LISTTEST_HDF)
	rm -f $(LISTTEST_SHOTS)-1.ppm
	HOMBRE_BUILD=$(BUILD) $(BOOT_CHECK) --no-startup --no-disk --hdf $(LISTTEST_HDF) \
	    --keys "l i s t t e s t ret" \
	    --mouse-after "listtest: ready" --mouse "$(LISTTEST_MOUSE)" \
	    $(LISTTEST_ABSENT) \
	    "listtest: picture 0 wide" "listtest: button 2" "listtest: row 65535" \
	    "listtest: event 128" "listtest: row 3" "listtest: event 1" "listtest: event 16" \
	    "listtest: scroller at 4" "listtest: closed" "m68k: C:listtest returned 0"

ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-listtest-picture: image $(LISTTEST_PICS_HDF)
	rm -f $(LISTTEST_SHOTS)-2.ppm
	HOMBRE_BUILD=$(BUILD) $(BOOT_CHECK) --no-startup --no-disk --hdf $(LISTTEST_PICS_HDF) \
	    --keys "a s s i g n spc l i b s shift-dot spc s y s shift-dot c l a s s e s spc a d d ret a d d d a t a t y p e s spc r e f r e s h spc q u i e t ret l i s t t e s t ret" \
	    --mouse-after "listtest: ready" \
	    --mouse "$(MONITOR_STEP);screendump $(LISTTEST_SHOTS)-2.ppm;mouse_move -62 -110;$(LISTTEST_CLICK)" \
	    $(LISTTEST_ABSENT) \
	    "png.datatype: 16x16 loaded" "listtest: picture 16 wide" "listtest: closed" \
	    "m68k: C:listtest returned 0"
	python3 -I tools/ppm_colours.py $(LISTTEST_SHOTS)-2.ppm 3FFFBF BF007F
else
check-listtest-picture:
	@echo "set DISK=<path to a Workbench 3.1 .dms or .adf>" >&2; exit 1
endif

# Runs requesttest from a hard disk: its ARexx host takes a command of its
# own, the pointer opens the requester of each of the three gadgets, a file is
# typed after the one that was chosen, and the close gadget ends the program.
REQUEST_HDF   := $(BUILD)/requesttest.hdf
REQUEST_SHOT  := $(BUILD)/requesttest.ppm
REQUEST_CLICK := mouse_button 1;mouse_button 0

$(REQUEST_HDF): $(MKHDF) $(BUILD)/m68k/requesttest.hunk
	$(MKHDF) --empty FFS Work --add DH0:requesttest=$(BUILD)/m68k/requesttest.hunk $@

check-requesters: image $(TEST_DISK) $(REQUEST_HDF)
	HOMBRE_BUILD=$(BUILD) $(BOOT_CHECK) --disk $(TEST_DISK) --hdf $(REQUEST_HDF) \
	    --keys "$$(tools/keys_of.sh 'dh0:requesttest')" \
	    --hmp-after "requesttest: ready" "mouse_move 116 -116;$(REQUEST_CLICK)" \
	    --hmp-after "requesttest: file RAM:picked" "mouse_move 0 22;$(REQUEST_CLICK)" \
	    --hmp-after "requesttest: font topaz.font" "mouse_move 0 22;$(REQUEST_CLICK)" \
	    --hmp-after "requesttest: mode 29000" "screendump $(REQUEST_SHOT);mouse_move -86 -44;$(REQUEST_CLICK);$(MONITOR_STEP);sendkey x;$(MONITOR_STEP);sendkey ret" \
	    --hmp-after "requesttest: file RAM:pickedx" "mouse_move -191 -15;$(REQUEST_CLICK)" \
	    --absent "panic:" --absent "requesttest: failed" \
	    "requesttest: name taken, error 3" "requesttest: command with 42" \
	    "requesttest: command says done" "requesttest: file RAM:picked" \
	    "requesttest: font topaz.font" "requesttest: mode 29000" \
	    "requesttest: file RAM:pickedx" "m68k: dh0:requesttest returned 0"

# Runs holdtest on one and four processors: the button goes down on a gadget
# of the window, then on one of its requester, and is let go a second after
# the program was told and called Request or EndRequest.
HOLD_HDF := $(BUILD)/holdtest.hdf

$(HOLD_HDF): $(MKHDF) $(BUILD)/m68k/holdtest.hunk
	$(MKHDF) --empty FFS Work --add DH0:holdtest=$(BUILD)/m68k/holdtest.hunk $@

check-held-gadget: image $(TEST_DISK) $(HOLD_HDF)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --hdf $(HOLD_HDF) --keys "$$(tools/keys_of.sh 'dh0:holdtest')" \
	        --hmp-after "holdtest: ready" "mouse_button 1" \
	        --hmp-after "holdtest: window gadget down" "$(WAIT_1S);mouse_button 0" \
	        --hmp-after "holdtest: Request waited" "mouse_button 1" \
	        --hmp-after "holdtest: requester gadget down" "$(WAIT_1S);mouse_button 0" \
	        --absent "panic:" --absent "holdtest: failed" \
	        "holdtest: Request waited" "holdtest: EndRequest waited" \
	        "m68k: dh0:holdtest returned 0" || exit 1; \
	done

# Runs directdraw from the shell: a borderless backdrop window on its own
# screen draws into the screen's bitmap, and rows 40..159 of plane 0 show
# the red pen 1 it filled with the processor.
DIRECT_SHOT := $(BUILD)/directdraw

check-direct-draw: image $(TEST_DISK)
	rm -f $(DIRECT_SHOT).ppm
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --disk $(TEST_DISK) \
	    --keys "d i r e c t d r a w ret" \
	    --hmp-after "directdraw: drawn" "screendump $(DIRECT_SHOT).ppm" \
	    --absent "panic:" --absent "directdraw: wrong" \
	    "directdraw: window draws into the screen's bitmap" \
	    "directdraw: drawn" "m68k: C:directdraw returned 0"
	python3 -I tools/ppm_colours.py $(DIRECT_SHOT).ppm FF0000

# The PAL boot screen (640x512) on a 640x512 display is shown pixel for pixel,
# on a 1280x1024 display it fills it, each pixel
# two by two host pixels, and on the 1280x800 one the checks use it fills that,
# each screen row one or two host rows high. The pointer sits in the middle,
# drawn at host resolution, so the 1280x800 picture leaves its place out.
PAL_SHOT := $(BUILD)/pal-display

check-pal-display: image $(TEST_DISK)
	rm -f $(PAL_SHOT)-1024.ppm $(PAL_SHOT)-800.ppm
	HOMBRE_BUILD=$(BUILD) $(BOOT_CHECK) --res 1280x1024 --disk $(TEST_DISK) --keys "e c h o spc h i ret" \
	    --hmp-after "shell: builtin echo returned 0" "info status;info status;screendump $(PAL_SHOT)-1024.ppm" \
	    "framebuffer: 1280x1024" "intuition: screen opened 640x512" "shell: builtin echo returned 0"
	python3 -I tools/ppm_scale.py $(PAL_SHOT)-1024.ppm 640 512
	HOMBRE_BUILD=$(BUILD) $(BOOT_CHECK) --disk $(TEST_DISK) --keys "e c h o spc h i ret" \
	    --hmp-after "shell: builtin echo returned 0" "info status;info status;screendump $(PAL_SHOT)-800.ppm" \
	    "framebuffer: 1280x800" "intuition: screen opened 640x512" "shell: builtin echo returned 0"
	python3 -I tools/ppm_scale.py $(PAL_SHOT)-800.ppm 640 512 --ignore 620 390 80 80
	rm -f $(PAL_SHOT)-512.ppm
	HOMBRE_BUILD=$(BUILD) $(BOOT_CHECK) --res 640x512 --disk $(TEST_DISK) --keys "e c h o spc h i ret" \
	    --hmp-after "shell: builtin echo returned 0" "info status;info status;screendump $(PAL_SHOT)-512.ppm" \
	    "framebuffer: 640x512" "intuition: screen opened 640x512" "shell: builtin echo returned 0"
	python3 -I tools/ppm_scale.py $(PAL_SHOT)-512.ppm 640 512 --ignore 300 230 80 80

# Runs smctest from the shell on one and four processors: the program stores
# a branch into its own code and runs it in the same basic block, so it counts
# right only when the translator follows the stores its programs make.
check-smc: image $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --keys "s m c t e s t ret" \
	        --absent "panic:" \
	        "m68k: C:smctest returned 0" || exit 1; \
	done

# Runs cpu020test from the shell on one and four processors: the machine
# says it is a 68020, and the program checks that it behaves as one.
check-cpu020: image $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --keys "c p u 0 2 0 t e s t ret" \
	        --absent "panic:" \
	        "m68k: processor 68020" "m68k: C:cpu020test returned 0" || exit 1; \
	done

# Picks a 68040 on the Hardware tab, restarts and runs cpu040test from the
# shell, on one and four processors: the program checks that the machine
# behaves as one, its floating-point unit and what a second task and an
# exception leave of the registers included.
check-cpu040: image $(WARM_IMAGE) $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	        --smp $$cores --disk $(TEST_DISK) \
	        --keys "f12 4 right right right 1 r y" --timeout 120 \
	        --hmp-after "warm: started by a restart" "$(MONITOR_STEP)" \
	        --hmp-after "shell: ready" "$(call PS2_TYPE,c p u 0 4 0 t e s t ret)" \
	        --absent "panic:" --after "warm: restart" \
	        "hardware: 68040, ECS, Turbo, On, carried over the restart" \
	        "m68k: processor 68040, as chosen" "m68k: speed of an A4000" \
	        "m68k: C:cpu040test returned 0" || exit 1; \
	done

# Runs ssptest from the shell on one and four processors and on a 68000:
# a program that points its supervisor stack at its own memory in a TRAP
# handler and its user stack at a table it reads with (SP)+ takes every
# frame on a supervisor stack and none below its user stack pointer. The
# shell runs a command after it on one A7 again.
SSP_SAY := "ssptest: Supervisor ran on the supervisor stack" \
    "ssptest: TRAP went to the supervisor stack" \
    "ssptest: the program's supervisor stack took the next frame" \
    "ssptest: interrupts kept off the table SP pointed at" "ssptest: done" \
    "m68k: C:ssptest returned 0"
SSP_IMAGE := $(BUILD)/ssp-warm.img

check-ssp: image $(WARM_IMAGE) $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --keys "s s p t e s t ret v e r s i o n ret" \
	        --absent "panic:" --absent "ssptest: wrong" \
	        --absent "exec: no supervisor stack" \
	        "m68k: processor 68020" $(SSP_SAY) \
	        "interrupts: given back for an ended program" \
	        "m68k: C:version returned 0" || exit 1; \
	done
	cp $(WARM_IMAGE) $(SSP_IMAGE)
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(SSP_IMAGE)) \
	    --disk $(TEST_DISK) --keys "f12 4 right up 1 r y" --timeout 120 \
	    --hmp-after "warm: started by a restart" "$(MONITOR_STEP)" \
	    --hmp-after "shell: ready" "$(call PS2_TYPE,s s p t e s t ret)" \
	    --absent "panic:" --absent "ssptest: wrong" --after "warm: restart" \
	    "m68k: processor 68000, as chosen" $(SSP_SAY)
	rm -f $(SSP_IMAGE)

# Runs bcpltest, a BCPL command made by hand, from the shell: its startup
# builds its global vector from the system's, and the BCPL library prints
# its arguments and gives its return code back.
check-bcpl: image $(TEST_DISK)
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --disk $(TEST_DISK) \
	    --keys "b c p l t e s t spc w o r l d ret b c p l t e s t spc w o r l d spc f a i l ret" \
	    --absent "panic:" --absent "which is not supported" \
	    "bcpltest: hello world, 42" "m68k: C:bcpltest returned 0" \
	    "m68k: C:bcpltest returned 10"

# Runs tracktest from the shell on one and four processors: a program
# started from AmigaDOS finds the disk in DF0: at the drive hardware, steps
# its head to track 0 and reads the boot block by disk DMA, as a game that
# loads with its own track loader does. The drives are turbo ones, as a
# first boot has them; a last run picks Normal on the Hardware tab and
# restarts, and finds the same at a real drive's speed.
check-tracktest: image $(WARM_IMAGE) $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --keys "t r a c k t e s t ret" \
	        --absent "panic:" --absent "tracktest: track 0 never came" \
	        "m68k: floppy Turbo" "tracktest: read the boot block from track 0" \
	        "m68k: C:tracktest returned 0" || exit 1; \
	done
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	    --disk $(TEST_DISK) --keys "f12 4 f 1 r y" --timeout 120 \
	    --hmp-after "warm: started by a restart" "$(MONITOR_STEP)" \
	    --hmp-after "shell: ready" "$(call PS2_TYPE,t r a c k t e s t ret)" \
	    --absent "panic:" --absent "tracktest: track 0 never came" \
	    --after "warm: restart" "m68k: floppy Normal" \
	    "tracktest: read the boot block from track 0" "m68k: C:tracktest returned 0"

# Runs alerttest from the shell on one and four processors: a screen's
# title bar shows in front of a backdrop window until ShowTitle puts it
# behind, ViewPortAddress gives the window's screen's ViewPort, and a
# recovery alert shows amber on black until the left button answers it.
ALERT_SHOT := $(BUILD)/alerttest.ppm

check-alerttest: image $(TEST_DISK)
	for cores in 1 4; do \
	    rm -f $(ALERT_SHOT) && \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --keys "a l e r t t e s t ret" \
	        --mouse-after "intuition: recovery alert shown" \
	        --mouse "screendump $(ALERT_SHOT);mouse_button 1;mouse_button 0" \
	        --absent "panic:" --absent "unimplemented LVO" --absent "alerttest: a check failed" \
	        "alerttest: viewport ok" "alerttest: title behind" "alerttest: title in front" \
	        "intuition: recovery alert shown" "alerttest: alert answered 1" \
	        "m68k: C:alerttest returned 0" && \
	    python3 -I tools/ppm_colours.py $(ALERT_SHOT) FFAA00 000000 || exit 1; \
	done

# Fast memory takes what the PC has left once the kernel has its share:
# on 1 and 2 GiB machines more than the 512 MiB it once stopped at, on a
# 3 GiB one all 1914 MiB the guest can address, part of it above 4 GiB,
# through both loaders and after a warm restart. fasttest writes each 2 MiB
# step of the largest block and reads it back.
FASTMEM_KEYS := "f a s t t e s t ret"
FASTMEM_MARKERS := --absent "panic:" --absent "fasttest: a step holds another" \
    --absent "fasttest: no block" "fasttest: every 2 MiB step holds its own address" \
    "m68k: C:fasttest returned 0"
FASTMEM_FULL := "memory: chip 64 MiB, fast 1914 MiB" "memory: fast memory at the guest's limit" \
    "MiB above 4 GiB" "fasttest: largest block over 1 GiB"

check-fastmem: image image-bios $(WARM_IMAGE) $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --keys $(FASTMEM_KEYS) $(FASTMEM_MARKERS) \
	        "memory: fast memory limited by the PC's memory" \
	        "fasttest: largest block over 512 MiB" || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --memory 3G \
	        --disk $(TEST_DISK) --keys $(FASTMEM_KEYS) $(FASTMEM_MARKERS) \
	        $(FASTMEM_FULL) || exit 1; \
	done
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --memory 2G --disk $(TEST_DISK) \
	    --keys $(FASTMEM_KEYS) $(FASTMEM_MARKERS) \
	    "memory: fast memory limited by the PC's memory" "fasttest: largest block over 1 GiB"
	$(BIOS_CHECK) --memory 3G --disk $(TEST_DISK) --keys $(FASTMEM_KEYS) \
	    $(FASTMEM_MARKERS) $(FASTMEM_FULL)
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) --memory 3G \
	    --disk $(TEST_DISK) --keys "f12 r y" $(WARM_MARKERS) "memory: chip 64 MiB, fast 1914 MiB"

# Memory past the guest holds RAM: and the hard disk caches: on a 3 GiB
# machine a 512 MiB file in RAM: leaves fast memory alone and the disk's
# cache grows to about 100 MiB; on a 2 GiB one, with nothing past the
# guest, RAM: stays in fast memory as before.
HIGHMEM_KEYS := "h i g h t e s t ret"
HIGHMEM_MARKERS := --absent "panic:" --absent "hightest: wrong" \
    "hightest: 512 MiB read back" "m68k: C:hightest returned 0"

check-highmem: image $(TEST_DISK) $(TEST_HDF)
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --memory 3G --disk $(TEST_DISK) \
	    --keys $(HIGHMEM_KEYS) $(HIGHMEM_MARKERS) "memory: high pool" \
	    "dos: RAM: keeps its files in high memory" "hightest: RAM: left fast memory alone"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --memory 2G --disk $(TEST_DISK) \
	    --keys $(HIGHMEM_KEYS) $(HIGHMEM_MARKERS) "memory: no high pool" \
	    "hightest: RAM: took fast memory"
	cp $(TEST_HDF) $(BUILD)/highmem-check.hdf
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --machine pc --memory 3G --no-disk \
	    --hdf $(BUILD)/highmem-check.hdf --hdf-bus ide --absent "panic:" \
	    "MiB in high memory" "startup: ended, returned 0"
	rm -f $(BUILD)/highmem-check.hdf

# Private memory on a machine with memory past the guest, on one and on
# four processors; two programs at one address, each with its own; eighty
# programs holding it at once; and a machine without it.
PRIVATE_MAIN := "privtest: exec offers private memory" \
    "privtest: 64 MiB of private memory hold their pattern" \
    "privtest: CopyMem reaches private memory" \
    "privtest: a store keeps its contents across maps" \
    "privtest: a task of the program shares it" \
    "privtest: dos reads and writes private memory" "m68k: C:privtest returned 0"
PRIVATE_TWO := "privtest: holding" "privtest: another program's memory is not here" \
    "privtest: freed, reading it again" "dos: C:privtest ended with BusError" \
    "exec: a program ended holding 2 MiB of private memory"

check-private: image $(TEST_DISK)
	for cores in 4 1; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --memory 3G --smp $$cores \
	        --disk $(TEST_DISK) --keys "p r i v t e s t ret" --absent "panic:" \
	        --absent "privtest: wrong" "memory: private window 1792 MiB on $$cores" \
	        $(PRIVATE_MAIN) || exit 1; \
	done
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --memory 3G --smp 4 --disk $(TEST_DISK) \
	    --keys "r u n spc p r i v t e s t spc h ret p r i v t e s t spc p ret" \
	    --absent "panic:" --absent "privtest: wrong" "m68k: #PF in translated code at rip" \
	    $(PRIVATE_TWO)
	bash tools/log_order.sh $(BUILD)/serial.log "privtest: holding" \
	    "privtest: another program's memory is not here" \
	    "exec: a program ended holding 2 MiB of private memory"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --memory 3G --smp 4 --disk $(TEST_DISK) \
	    --keys "p r i v t e s t spc m ret" --absent "panic:" --absent "privtest: wrong" \
	    "privtest: 80 programs hold private memory at once" "m68k: C:privtest returned 0"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --memory 1G --disk $(TEST_DISK) \
	    --keys "p r i v t e s t ret" --absent "panic:" --absent "privtest: wrong" \
	    "privtest: exec offers private memory" \
	    "privtest: no private memory on this machine" "m68k: C:privtest returned 0"

# Hombre's own Avail: on a 3 GiB machine it shows the memory past the guest
# and what private memory can get, and Resident lists it; on a 2 GiB one,
# with no pool, it prints the 3.1 table alone. The test disk has no C:Avail.
check-avail: image $(TEST_DISK)
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --memory 3G --disk $(TEST_DISK) \
	    --keys "a v a i l ret a v a i l spc c h i p spc f a s t ret r e s i d e n t ret" \
	    --absent "panic:" --absent "shell: unknown command" \
	    "Type  Available    In-Use   Maximum   Largest" "High memory in use:" \
	    "Private memory, for AllocPrivate and CreatePrivateStore:" \
	    "shell: builtin avail returned 0" "only one of CHIP, FAST, or TOTAL allowed" \
	    "shell: builtin avail returned 5" "Avail                      INTERNAL"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --memory 2G --disk $(TEST_DISK) \
	    --keys "a v a i l ret" --absent "panic:" --absent "High memory in use:" \
	    "memory: no high pool" "Type  Available    In-Use   Maximum   Largest" \
	    "shell: builtin avail returned 0"

# Runs audiotest from the shell on one and four processors: AUD0's
# interrupt comes once a block, to the handler SetIntVector put in place
# and to a program's own at the level 4 autovector, which also takes a word
# written to AUD0DAT by hand at once. audio.device keeps time, and its
# sound and replies go on under Forbid.
AUDIOTEST_KEYS = a u d i o t e s t ret a u d i o t e s t spc v ret \
                 a u d i o t e s t spc m ret a u d i o t e s t spc d ret
check-audio: image $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --keys "$(AUDIOTEST_KEYS)" \
	        --absent "panic:" --absent "audiotest: the audio interrupt never came" \
	        --absent "audiotest: the audio interrupt did not come once a block" \
	        --absent "audiotest: the level 4 handler took a manual word late" \
	        --absent "audiotest: audio.device lost time" \
	        --absent "audiotest: audio.device stood still under Forbid" \
	        --absent "audiotest: audio.device could not be opened" \
	        "audiotest: the audio interrupt ran its handler once a block" \
	        "audiotest: the level 4 handler ran once a block" \
	        "audiotest: the level 4 handler took each manual word at once" \
	        "audiotest: audio.device kept time" \
	        "audiotest: audio.device played on under Forbid" \
	        "interrupts: given back for an ended program" || exit 1; \
	done

# The monitor's Hardware tab picks what the machine starts with next. A
# first boot has a 68020, the ECS chips, turbo floppy drives and the keyboard
# joystick on, and chiptest finds the first two; the machine runs at an
# A1200's speed. Then the tab picks a 68000 and the OCS chips, a 68020 and
# the AGA chips, and Auto and Hombre's chips, R restarts Hombre each time,
# and chiptest finds what was picked; Hombre's chips are AGA's to programs.
# One more run ticks the maximum speed box, keeping the rest, and finds
# the machine at maximum speed. The last two runs flip the floppy speed to
# Normal and the keyboard joystick off, keeping the rest. Each time chiptest
# also finds a PAL machine: VPOSR's chip identity, GfxBase's DisplayFlags
# and ExecBase's VBlankFrequency.
HARDWARE_PICK = --keys "f12 4 $(1) 1 r y" --timeout 120 \
    --hmp-after "warm: started by a restart" "$(MONITOR_STEP)" \
    --hmp-after "shell: ready" "$(call PS2_TYPE,c h i p t e s t spc $(2) ret)" \
    --absent "panic:" --after "warm: restart"
check-hardware: image $(WARM_IMAGE) $(TEST_DISK)
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --disk $(TEST_DISK) \
	    --keys "c h i p t e s t spc e 2 ret" --absent "panic:" \
	    "hardware: Auto, ECS, Turbo, On, default" "m68k: processor 68020" "m68k: chip set ECS" \
	    "m68k: floppy Turbo" "m68k: joystick On" "m68k: speed of an A1200" \
	    "m68k: C:chiptest returned 0"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	    --disk $(TEST_DISK) $(call HARDWARE_PICK,right up,o 0) \
	    "hardware: 68000, OCS, Turbo, On, carried over the restart" \
	    "m68k: processor 68000, as chosen" "m68k: chip set OCS" \
	    "m68k: C:chiptest returned 0"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	    --disk $(TEST_DISK) $(call HARDWARE_PICK,right right down,a 2) \
	    "hardware: 68020, AGA, Turbo, On, carried over the restart" \
	    "m68k: processor 68020, as chosen" "m68k: chip set AGA" \
	    "m68k: C:chiptest returned 0"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	    --disk $(TEST_DISK) $(call HARDWARE_PICK,down down,a 2) \
	    "hardware: Auto, Hombre, Turbo, On, carried over the restart" \
	    "m68k: processor 68020" "m68k: chip set Hombre" \
	    "m68k: C:chiptest returned 0"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	    --disk $(TEST_DISK) $(call HARDWARE_PICK,s,e 2) \
	    "hardware: Auto, ECS, Turbo, On, maximum speed, carried over the restart" \
	    "m68k: speed maximum" \
	    "m68k: C:chiptest returned 0"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	    --disk $(TEST_DISK) $(call HARDWARE_PICK,f,e 2) \
	    "hardware: Auto, ECS, Normal, On, carried over the restart" \
	    "m68k: processor 68020" "m68k: chip set ECS" "m68k: floppy Normal" \
	    "m68k: C:chiptest returned 0"
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	    --disk $(TEST_DISK) $(call HARDWARE_PICK,j,e 2) \
	    "hardware: Auto, ECS, Turbo, Off, carried over the restart" \
	    "m68k: processor 68020" "m68k: chip set ECS" "m68k: joystick Off" \
	    "m68k: C:chiptest returned 0"

# Runs pacetest from the shell on one and four processors: Auto's 68020 with
# pacetest a1200 and pacetest a1200 chip hires4, a 68000 picked on F12 with
# pacetest a500, pacetest a500 chip hires4 and pacetest a500 chip lores4,
# and a 68000 ticked for maximum speed with pacetest max and pacetest max
# chip hires4. Each returns 0 when its delay loops and fade pattern took
# the time of the processor the log names. tools/pace_check.sh boots a step
# whose counts are out of range again: a wrong speed is so in every boot.
PACE_PICK = --keys "f12 4 $(1) 1 r y" --timeout 120 \
    --hmp-after "warm: started by a restart" "$(MONITOR_STEP)" \
    --hmp-after "shell: ready" "$(call PS2_TYPE,p a c e t e s t spc $(2) ret)" \
    --absent "panic:" --after "warm: restart"
check-pacing: image $(WARM_IMAGE) $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/pace_check.sh "pacetest a1200, smp $$cores" \
	        --smp $$cores --disk $(TEST_DISK) \
	        --keys "p a c e t e s t spc a 1 2 0 0 ret" --absent "panic:" \
	        "m68k: processor 68020" "m68k: speed of an A1200" \
	        "m68k: C:pacetest returned 0" || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/pace_check.sh "pacetest a1200 chip hires4, smp $$cores" \
	        --smp $$cores --disk $(TEST_DISK) \
	        --keys "p a c e t e s t spc a 1 2 0 0 spc c h i p spc h i r e s 4 ret" \
	        --absent "panic:" \
	        "m68k: processor 68020" "m68k: speed of an A1200" \
	        "m68k: C:pacetest returned 0" || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/pace_check.sh "pacetest a500, smp $$cores" \
	        --image $(notdir $(WARM_IMAGE)) \
	        --smp $$cores --disk $(TEST_DISK) $(call PACE_PICK,right up,a 5 0 0) \
	        "m68k: processor 68000, as chosen" "m68k: speed of an A500" \
	        "m68k: C:pacetest returned 0" || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/pace_check.sh "pacetest max, smp $$cores" \
	        --image $(notdir $(WARM_IMAGE)) \
	        --smp $$cores --disk $(TEST_DISK) $(call PACE_PICK,right up s,m a x) \
	        "m68k: processor 68000, as chosen" "m68k: speed maximum" \
	        "m68k: C:pacetest returned 0" || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/pace_check.sh "pacetest a500 chip hires4, smp $$cores" \
	        --image $(notdir $(WARM_IMAGE)) \
	        --smp $$cores --disk $(TEST_DISK) $(call PACE_PICK,right up,a 5 0 0 spc c h i p spc h i r e s 4) \
	        "m68k: processor 68000, as chosen" "m68k: speed of an A500" \
	        "m68k: C:pacetest returned 0" || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/pace_check.sh "pacetest max chip hires4, smp $$cores" \
	        --image $(notdir $(WARM_IMAGE)) \
	        --smp $$cores --disk $(TEST_DISK) $(call PACE_PICK,right up s,m a x spc c h i p spc h i r e s 4) \
	        "m68k: processor 68000, as chosen" "m68k: speed maximum" \
	        "m68k: C:pacetest returned 0" || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/pace_check.sh "pacetest a500 chip lores4, smp $$cores" \
	        --image $(notdir $(WARM_IMAGE)) \
	        --smp $$cores --disk $(TEST_DISK) $(call PACE_PICK,right up,a 5 0 0 spc c h i p spc l o r e s 4) \
	        "m68k: processor 68000, as chosen" "m68k: speed of an A500" \
	        "m68k: C:pacetest returned 0" || exit 1; \
	done

# Runs copperbars and speedtest from the shell on one and four processors
# and checks the processor speed the monitor reports when it closes: Auto
# paced reports 14 MHz; unpaced speedtest reports neither 14 nor 7; a
# 68000 picked on F12 reports 7 MHz paced and not 7 at maximum speed; and
# after a click ends copperbars, speedtest reports not 14.
SPEED_WAIT := $(WAIT_4S)
SPEED_SHOW = $(call PS2_TYPE,$(1));$(SPEED_WAIT);sendkey f12;$(MONITOR_STEP);sendkey 4;$(SPEED_WAIT);$(SPEED_WAIT);sendkey f12
check-speedline: image $(WARM_IMAGE) $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --timeout 150 --absent "panic:" \
	        --hmp-after "shell: ready" "$(call SPEED_SHOW,c o p p e r b a r s ret)" \
	        "m68k: paced Hombre Shell" "monitor: closed by F12, processor speed 14." || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --timeout 150 --absent "panic:" \
	        --hmp-after "shell: ready" "$(call SPEED_SHOW,s p e e d t e s t ret)" \
	        --absent ", processor speed 14." --absent ", processor speed 7." \
	        "m68k: running C:speedtest" "monitor: closed by F12, processor speed " || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	        --smp $$cores --disk $(TEST_DISK) --timeout 150 \
	        --keys "f12 4 right up 1 r y" \
	        --hmp-after "warm: started by a restart" "$(MONITOR_STEP)" \
	        --hmp-after "shell: ready" "$(call SPEED_SHOW,c o p p e r b a r s ret)" \
	        --absent "panic:" --after "warm: restart" \
	        "m68k: processor 68000, as chosen" "monitor: closed by F12, processor speed 7." \
	        || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	        --smp $$cores --disk $(TEST_DISK) --timeout 150 \
	        --keys "f12 4 right up s 1 r y" \
	        --hmp-after "warm: started by a restart" "$(MONITOR_STEP)" \
	        --hmp-after "shell: ready" "$(call SPEED_SHOW,c o p p e r b a r s ret)" \
	        --absent "panic:" --absent ", processor speed 7." --after "warm: restart" \
	        "m68k: speed maximum" "monitor: closed by F12, processor speed " || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --timeout 150 --absent "panic:" \
	        --hmp-after "shell: ready" "$(call PS2_TYPE,c o p p e r b a r s ret);$(SPEED_WAIT);$(SPEED_WAIT);mouse_button 1;mouse_button 0;$(SPEED_WAIT);$(SPEED_WAIT);$(call SPEED_SHOW,s p e e d t e s t ret)" \
	        --absent ", processor speed 14." \
	        "m68k: C:copperbars returned 0" "m68k: running C:speedtest" \
	        "monitor: closed by F12, processor speed " || exit 1; \
	done

# Types copperbars at the shell on one and four processors, flips the
# monitor's Maximum speed tick while it runs and checks the processor speed
# the log reports, with no panic: Auto ticked for maximum speed logs maximum
# speed and closes at neither 14 nor 7 MHz; Auto ticked and unticked in one
# run logs an A1200's speed after the tick, paces copperbars again and
# closes at 14 MHz; a 68000 picked on F12 ticked and unticked logs an
# A500's speed after the tick and closes at 7 MHz; and a 68000 started at
# maximum speed logs maximum speed after the restart, then an A500's speed
# with copperbars paced again, closing at 7 MHz.
LIVE_FLIP = sendkey f12;$(MONITOR_STEP);sendkey 4;$(MONITOR_STEP);sendkey s;$(MONITOR_STEP);$(SPEED_WAIT);$(SPEED_WAIT);sendkey f12;$(MONITOR_STEP)
check-livespeed: image $(WARM_IMAGE) $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --timeout 200 --absent "panic:" \
	        --hmp-after "shell: ready" "$(call PS2_TYPE,c o p p e r b a r s ret);$(SPEED_WAIT);$(LIVE_FLIP)" \
	        --absent ", processor speed 14." --absent ", processor speed 7." \
	        "m68k: paced Hombre Shell" \
	        "monitor: hardware cpu=auto chipset=ecs floppy=turbo joystick=on maxspeed=on" \
	        "m68k: speed maximum" "monitor: closed by F12, processor speed " || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --timeout 200 --absent "panic:" \
	        --hmp-after "shell: ready" "$(call PS2_TYPE,c o p p e r b a r s ret);$(SPEED_WAIT);$(LIVE_FLIP);$(LIVE_FLIP)" \
	        --after "m68k: speed maximum" \
	        "m68k: speed of an A1200" "m68k: paced Hombre Shell" \
	        "monitor: closed by F12, processor speed 14." || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	        --smp $$cores --disk $(TEST_DISK) --timeout 200 \
	        --keys "f12 4 right up 1 r y" \
	        --hmp-after "warm: started by a restart" "$(MONITOR_STEP)" \
	        --hmp-after "shell: ready" "$(call PS2_TYPE,c o p p e r b a r s ret);$(SPEED_WAIT);$(LIVE_FLIP);$(LIVE_FLIP)" \
	        --absent "panic:" --after "warm: restart" --after "m68k: speed maximum" \
	        "m68k: speed of an A500" "monitor: closed by F12, processor speed 7." || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	        --smp $$cores --disk $(TEST_DISK) --timeout 200 \
	        --keys "f12 4 right up s 1 r y" \
	        --hmp-after "warm: started by a restart" "$(MONITOR_STEP)" \
	        --hmp-after "shell: ready" "$(call PS2_TYPE,c o p p e r b a r s ret);$(SPEED_WAIT);$(LIVE_FLIP)" \
	        --absent "panic:" --after "warm: restart" \
	        "m68k: speed maximum" "m68k: speed of an A500" \
	        "m68k: paced Hombre Shell" \
	        "monitor: closed by F12, processor speed 7." || exit 1; \
	done

# Shows what SysInfo says of the machine for each choice of the Hardware
# tab: Auto, a 68000 and a 68020, and each chip set. SYSINFO_HDF names a
# hardfile with SysInfo/SysInfo on it. A copy of it is attached as DH0: and
# removed at the end; the file itself is only read. SysInfo runs from the
# Shell, and the screen is dumped to $(BUILD)/sysinfo-<cpu>-<chips>.ppm
# for a person to read. No other check runs this one.
SYSINFO_COPY  := $(BUILD)/sysinfo-hdf.img
SYSINFO_RUN    = $(call PS2_TYPE,d h 0 shift-dot s y s i n f o shift-7 s y s i n f o ret);$(WAIT_4S);$(WAIT_4S);$(WAIT_4S);screendump $(abspath $(BUILD))/sysinfo-$(1).ppm;sendkey f12
SYSINFO_PICKS := "right up:68000-ocs:OCS" "right right down:68020-aga:AGA" \
                 "down down:auto-hombre:Hombre" "right:68000-ecs:ECS"
ifdef SYSINFO_HDF
check-sysinfo: image $(WARM_IMAGE) $(TEST_DISK) $(ADFTOOL)
	$(CHECK_DISK) SYSINFO_HDF "a hardfile with SysInfo/SysInfo on it" SysInfo/SysInfo
	cp $(SYSINFO_HDF) $(SYSINFO_COPY)
	status=0; \
	HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --disk $(TEST_DISK) --hdf $(SYSINFO_COPY) \
	    --timeout 120 --hmp-after "shell: ready" "$(call SYSINFO_RUN,auto-ecs)" \
	    --absent "panic:" "m68k: chip set ECS" "monitor: open" || status=1; \
	for pick in $(SYSINFO_PICKS); do \
	    keys=$${pick%%:*}; rest=$${pick#*:}; name=$${rest%%:*}; chips=$${rest#*:}; \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --image $(notdir $(WARM_IMAGE)) \
	        --disk $(TEST_DISK) --hdf $(SYSINFO_COPY) --timeout 180 \
	        --keys "f12 4 $$keys 1 r y" \
	        --hmp-after "warm: started by a restart" "$(MONITOR_STEP)" \
	        --hmp-after "shell: ready" "$(call SYSINFO_RUN,$$name)" \
	        --absent "panic:" --after "warm: restart" "m68k: chip set $$chips" \
	        "monitor: open" || status=1; \
	done; \
	rm -f $(SYSINFO_COPY); exit $$status
else
check-sysinfo:
	@echo "set SYSINFO_HDF=<a hardfile with SysInfo/SysInfo on it>" >&2; exit 1
endif

# Runs sockettest on one and four processors: without a card, over the
# loopback interface, and with a card, with an echo peer on QEMU's user
# network.
.PHONY: check-bsdsocket
check-bsdsocket: image $(TEST_DISK)
	for cores in 1 4; do \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --keys "s o c k e t t e s t ret" --absent "panic:" \
	        "net: loopback only" "bsdsocket: ready" \
	        "m68k: C:sockettest returned 0" || exit 1; \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --net-echo --keys "s o c k e t t e s t spc e c h o ret" --absent "panic:" \
	        "net: wired address 10.0.2.15/24 gateway 10.0.2.2 by DHCP" \
	        "m68k: C:sockettest returned 0" || exit 1; \
	done

# Runs the BCPL commands of a Workbench 1.x disk in DISK. The Extras disk of
# the same release has no C directory, and the commands of a Workbench 2.0
# disk or later are not BCPL.
ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-bcpl-disk: image $(ADFTOOL)
	$(CHECK_DISK) --bcpl DISK $(WB1_DISK) C/Type C/List C/Info C/Assign C/Date C/Dir
	$(CHECK_DISK) DISK $(WB1_DISK) S/Startup-Sequence
	$(BOOT_CHECK) --no-startup --disk "$$DISK" \
	    --keys "t y p e spc s shift-dot s t a r t u p slash s e q u e n c e ret l i s t spc c ret i n f o ret a s s i g n ret d a t e ret d i r spc s ret" \
	    --absent "which is not supported" --absent "panic:" \
	    "m68k: C:type returned 0" "m68k: C:list returned 0" "m68k: C:info returned 0" \
	    "m68k: C:assign returned 0" "m68k: C:date returned 0" "m68k: C:dir returned 0"
else
check-bcpl-disk:
	@echo set DISK to $(WB1_DISK) >&2; exit 1
endif

# Boots a real Workbench 3.1 disk, given as DISK=<path to a .dms or .adf> on
# the command line or in the environment. The default test disk does not
# count. The markers are those of the Workbench disk and are pinned to it.
ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-workbench: image $(ADFTOOL)
	$(CHECK_DISK) --volume Workbench3.1 DISK $(WB31_DISK) S/Startup-Sequence C/Version \
	    C/Assign C/AddDataTypes C/IPrefs C/LoadWB C/List C/Copy Utilities/Clock
	$(BOOT_CHECK) --no-ps2 --disk "$$DISK" \
	    --absent "panic:" --absent "intuition: window opened HombreShell" "Hombre kernel booted" "pci: " \
	    "virtio-blk: read ok" "disk: DMS HEAVY2, 80 tracks" \
	    "volume: Workbench3.1 (FFS)" "  S/" "  C/" "S:Startup-Sequence:" \
	    "; Startup-Sequence for low-density floppies" "usb: no controller" \
	    "intuition: screen opened 640x512" \
	    "startup: running S:Startup-Sequence" \
	    "m68k: running C:Version" "m68k: C:Version returned 0" \
	    "m68k: Workbench3.1:C/Assign returned 0" \
	    "m68k: C:AddDataTypes returned 0" "m68k: C:IPrefs returned 0" "workbench: started" \
	    "intuition: window Workbench opened" "shell: builtin EndCLI returned 0" \
	    "startup: ended, returned 0" "shell: boot shell ended" \
	    "boot: the boot shell ended" "boot: the system runs on, F12 opens the monitor"
	bash tools/log_order.sh build/serial.log "startup: running S:Startup-Sequence" \
	    "workbench: started" "shell: boot shell ended"
	$(BOOT_CHECK) --no-startup --disk "$$DISK" \
	    --keys "d i r ret l i s t spc c ret t y p e spc s shift-dot s t a r t u p slash s e q u e n c e ret i n f o ret a s s i g n ret d a t e ret w h i c h spc d i r ret c d spc c ret c d spc shift-7 ret a s k spc q ret y ret w h y ret r u n spc w a i t spc 3 ret e c h o spc h i ret" \
	    "m68k: C:dir returned 0" "m68k: C:list returned 0" "Directory \"C\" on" \
	    "m68k: C:type returned 0" "Workbench3.1 [Mounted]" "m68k: C:info returned 0" \
	    "LIBS           Workbench3.1:Libs" "m68k: C:assign returned 0" \
	    "m68k: C:date returned 0" "m68k: C:which returned 0" \
	    "shell: builtin cd returned 0" "shell: builtin ask returned 5" \
	    "shell: builtin why returned 0" "[CLI 2]" \
	    "shell: builtin echo returned 0" "dos: CLI 2 ended, returned 0"
	bash tools/log_order.sh build/serial.log "shell: builtin echo returned 0" \
	    "dos: CLI 2 ended, returned 0"
	$(BOOT_CHECK) --no-startup --disk "$$DISK" \
	    --keys "n e w s h e l l ret s t a t u s ret r u n spc w a i t spc 6 0 ret b r e a k spc 3 ret s t a t u s ret" \
	    "shell: new shell 2" "Process  2:" "[CLI 3]" \
	    "m68k: C:break returned 0" "dos: CLI 3 ended"
	bash tools/log_order.sh build/serial.log "m68k: running C:break" \
	    "dos: CLI 3 ended"
	$(BOOT_CHECK) --no-startup --disk "$$DISK" \
	    --keys "r u n spc u t i l i t i e s shift-7 c l o c k ret e c h o spc h i ret" \
	    "[CLI 2]" "intuition: window Clock opened" "shell: builtin echo returned 0"
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --keys "l o a d w b ret" \
	    "m68k: running C:loadwb" "workbench: started" \
	    "workbench: volume Workbench3.1" "workbench: volume Ram Disk" \
	    "intuition: window Workbench opened"
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --keys "l o a d w b ret" \
	    --mouse-after "workbench: volume Ram Disk" \
	    --mouse "mouse_move 95 -85;mouse_move 95 -85;mouse_move 70 0;mouse_button 1;mouse_button 0;mouse_button 1;mouse_button 0;mouse_move -75 12;mouse_move -100 0;mouse_move -100 0;mouse_move -100 0;mouse_move -55 0;mouse_button 1;mouse_button 0;mouse_button 1;mouse_button 0;mouse_move 125 30;mouse_button 1;mouse_button 0;mouse_button 1;mouse_button 0" \
	    "workbench: opened Workbench3.1" "workbench: opened Utilities" \
	    "workbench: started Clock" "intuition: window Clock opened"
	$(BOOT_CHECK) --no-startup --disk "$$DISK" \
	    --keys "m a k e d i r spc r a m shift-dot x ret c o p y spc s shift-dot s t a r t u p slash s e q u e n c e spc r a m shift-dot x ret t y p e spc r a m shift-dot x shift-7 s t a r t u p slash s e q u e n c e ret r e n a m e spc r a m shift-dot x spc r a m shift-dot y ret p r o t e c t spc r a m shift-dot y shift-7 s t a r t u p slash s e q u e n c e spc s spc a d d ret f i l e n o t e spc r a m shift-dot y shift-7 s t a r t u p slash s e q u e n c e spc h e l l o ret l i s t spc r a m shift-dot y ret d e l e t e spc r a m shift-dot y spc a l l ret d i r spc r a m shift-dot ret s e t e n v spc f o o spc b a r ret g e t e n v spc f o o ret t y p e spc e n v shift-dot f o o ret i n f o ret w a i t spc 1 ret" \
	    "m68k: C:makedir returned 0" "m68k: C:copy returned 0" \
	    "; Startup-Sequence for low-density floppies" "m68k: C:rename returned 0" \
	    "m68k: C:protect returned 0" "m68k: C:filenote returned 0" \
	    "Directory \"ram:y\" on" ": hello" "m68k: C:list returned 0" \
	    "ram:y  Deleted" "m68k: C:delete returned 0" "     T (dir)" \
	    "shell: builtin setenv returned 0" "shell: builtin getenv returned 0" \
	    "Read/Write Ram Disk" "m68k: C:info returned 0" "m68k: C:wait returned 0"
else
check-workbench:
	@echo "set DISK=<path to a Workbench .dms or .adf>" >&2; exit 1
endif

# NoFastMem from the Workbench disk: its patches reach Hombre's own calls,
# so the title bar shows no other memory until a second run takes them off.
ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-nofastmem: image $(ADFTOOL)
	$(CHECK_DISK) DISK $(WB31_DISK) C/LoadWB C/Wait System/NoFastMem
	$(BOOT_CHECK) --no-startup --disk "$$DISK" \
	    --keys "l o a d w b ret w a i t spc 3 ret r u n spc s y s shift-dot s y s t e m shift-7 n o f a s t m e m ret w a i t spc 5 ret a v a i l ret r u n spc s y s shift-dot s y s t e m shift-7 n o f a s t m e m ret w a i t spc 5 ret e c h o spc d o n e ret" \
	    --absent "original run" --absent "patch on" \
	    "workbench: title other mem 0" "shell: builtin avail returned 0" \
	    "fast          0         0         0         0" \
	    "workbench: title other mem back" "shell: builtin echo returned 0"
	bash tools/log_order.sh build/serial.log "workbench: title other mem 0" \
	    "shell: builtin avail returned 0" "workbench: title other mem back"
else
check-nofastmem:
	@echo "set DISK=<path to a Workbench .dms or .adf>" >&2; exit 1
endif

# A kernel that patches itself once at boot, through the x86-64 interface.
# The object with the self-test is made again on both sides of the check.
check-patch-selftest: $(TEST_DISK)
	touch kernel/amiga/run.cpp
	$(MAKE) image KCXXEXTRA=-DHOMBRE_PATCH_SELFTEST
	$(BOOT_CHECK) --no-startup --disk $(TEST_DISK) "patch: self-test ok"
	touch kernel/amiga/run.cpp

# Runs WBPattern from the 3.1 Extras disk in DF1:, given as DISK1 beside the
# Workbench disk in DISK: a preset and Use write its prefs, and the
# Workbench that LoadWB starts after it reads them for its backdrop.
# Both boots skip the Startup-Sequence and run AddDataTypes, which
# WBPattern needs, by hand. The second picks a picture through the file
# requester: Type to
# Picture, Select Picture, "Pics:" typed into the Drawer field, a double
# click into the Pics drawer, the scroller dragged to its end, Zz.ilbm (the
# last file, shown only scrolled) clicked, OK and Use. Each wait is a
# second of no-op moves.
#
# The last boot runs Palette three times, with IPrefs and no saved screen
# mode: Quit chosen from a menu held open for a while, Quit by its command
# key, and Use, after which the Workbench keeps its screen. Up and Return in
# the shell run Palette again. A fourth boot assigns ENV: as the
# Startup-Sequence does, so the seeded screenmode.prefs reaches IPrefs; under
# ECS the Workbench must keep its screen and Palette must open on it.
WBP_CLICK := mouse_button 1;mouse_button 0
WBP_WAIT  := mouse_move 0 0;mouse_move 0 0;mouse_move 0 0;mouse_move 0 0
WBPATTERN_PICTURE_MOUSE := mouse_move -90 -153;$(WBP_CLICK);mouse_move 0 17;$(WBP_CLICK);\
    $(WBP_WAIT);$(WBP_WAIT);mouse_move 0 47;$(WBP_CLICK);\
    sendkey shift-p;sendkey i;sendkey c;sendkey s;sendkey shift-dot;sendkey ret;\
    $(WBP_WAIT);$(WBP_WAIT);mouse_move -160 -78;$(WBP_CLICK);$(WBP_CLICK);\
    $(WBP_WAIT);$(WBP_WAIT);$(WBP_WAIT);$(WBP_WAIT);\
    mouse_move 262 10;mouse_button 1;mouse_move 0 39;mouse_move 0 39;mouse_button 0;\
    $(WBP_WAIT);mouse_move -262 -25;$(WBP_CLICK);$(WBP_WAIT);\
    mouse_move 0 41;$(WBP_CLICK);$(WBP_WAIT);$(WBP_WAIT);\
    mouse_move 248 -25;$(WBP_CLICK)
PALETTE_AGAIN := $(WBP_WAIT);sendkey up;sendkey ret;$(WBP_WAIT);$(WBP_WAIT);$(WBP_WAIT)
PALETTE_MOUSE := $(WBP_WAIT);mouse_move -127 -127;mouse_move -127 -68;mouse_move -46 0;\
    mouse_button 2;$(WBP_WAIT);$(WBP_WAIT);$(WBP_WAIT);mouse_move 5 32;mouse_button 0;\
    $(PALETTE_AGAIN);sendkey meta_r-q;\
    $(PALETTE_AGAIN);mouse_move 127 123;mouse_move 127 0;mouse_move 30 0;$(WBP_CLICK)

ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK)),$(strip $(DISK1))),)
check-wbpattern: image $(PIC_DISK) $(ADFTOOL)
	$(CHECK_DISK) DISK $(WB31_DISK) C/Assign C/AddDataTypes C/IPrefs C/LoadWB
	$(CHECK_DISK) --volume Extras3.1 DISK1 "the Extras 3.1 disk, a .dms or .adf" \
	    Prefs/WBPattern Prefs/Palette
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --disk1 "$$DISK1" \
	    --keys "a d d d a t a t y p e s spc r e f r e s h spc q u i e t ret e x t r a s 3 dot 1 shift-dot p r e f s shift-7 w b p a t t e r n ret l o a d w b ret" \
	    --mouse-after "intuition: window WBPattern Preferences opened" \
	    --mouse "mouse_move 50 -117;mouse_button 1;mouse_button 0;mouse_move -52 29;mouse_button 1;mouse_button 0" \
	    "intuition: window WBPattern Preferences opened" \
	    "m68k: extras3.1:prefs/wbpattern returned 0" \
	    "workbench: backdrop patterns read"
	bash tools/log_order.sh build/serial.log \
	    "m68k: extras3.1:prefs/wbpattern returned 0" "workbench: backdrop patterns read"
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --disk1 "$$DISK1" --disk2 $(PIC_DISK) \
	    --keys "a d d d a t a t y p e s spc r e f r e s h spc q u i e t ret e x t r a s 3 dot 1 shift-dot p r e f s shift-7 w b p a t t e r n ret l o a d w b ret" \
	    --mouse-after "intuition: window WBPattern Preferences opened" \
	    --mouse "$(WBPATTERN_PICTURE_MOUSE)" \
	    "intuition: window Select Picture opened" \
	    "m68k: extras3.1:prefs/wbpattern returned 0" \
	    "workbench: backdrop picture Pics:Pics/Zz.ilbm"
	bash tools/log_order.sh build/serial.log \
	    "m68k: extras3.1:prefs/wbpattern returned 0" \
	    "workbench: backdrop picture Pics:Pics/Zz.ilbm"
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --disk1 "$$DISK1" \
	    --keys "a s s i g n spc l i b s shift-dot spc s y s shift-dot c l a s s e s spc a d d ret i p r e f s ret l o a d w b ret e x t r a s 3 dot 1 shift-dot p r e f s shift-7 p a l e t t e ret" \
	    --mouse-after "intuition: window Palette Preferences opened" \
	    --mouse "$(PALETTE_MOUSE)" \
	    --absent "intuition: Workbench screen " \
	    "m68k: extras3.1:prefs/palette returned 0" "intuition: Workbench opened"
	test "$$(grep -c 'm68k: extras3.1:prefs/palette returned 0' build/serial.log)" -eq 3
	bash tools/log_order.sh build/serial.log \
	    "m68k: extras3.1:prefs/palette returned 0" "intuition: Workbench opened"
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --disk1 "$$DISK1" \
	    --keys "a s s i g n spc e n v shift-dot spc r a m shift-dot e n v ret a s s i g n spc l i b s shift-dot spc s y s shift-dot c l a s s e s spc a d d ret i p r e f s ret l o a d w b ret e x t r a s 3 dot 1 shift-dot p r e f s shift-7 p a l e t t e ret" \
	    --absent "intuition: Workbench screen " \
	    "intuition: window Palette Preferences opened"
else
check-wbpattern:
	@echo "set DISK=<Workbench disk> and DISK1=<Extras disk>" >&2; exit 1
endif

# Boots a hard disk with the PNG icons mkpicdisk writes: the volume's
# Disk.info, Hello.info and the WBStartup tool wbpng with its own dual PNG
# icon. The Workbench must draw the volume icon with alpha; the screen is
# dumped and must hold the icon's white in its middle and the backdrop in its
# clear corner.
PNGICONS_WAIT := mouse_move 0 0;mouse_move 0 0;mouse_move 0 0;mouse_move 0 0
check-pngicons: image $(PNGICONS_HDF)
	rm -f $(PNGICONS_PPM)
	$(BOOT_CHECK) --no-startup --no-disk --hdf $(PNGICONS_HDF) \
	    --keys "l o a d w b ret" \
	    --mouse-after "workbench: root window drawn" \
	    --mouse "$(PNGICONS_WAIT);screendump $(PNGICONS_PPM)" \
	    --absent "unimplemented LVO" --absent "panic:" \
	    "workbench: started" "workbench: started wbpng" \
	    "workbench: root window drawn"
	python3 -I tools/ppm_colours.py $(PNGICONS_PPM) FFFFFF@1158,67 AAAAAA@1128,50

# Boots a hard disk whose Disk.info keeps View By Name and Show All Files:
# the volume's window opens as a list. The strip and a button face of its
# toolbar are dumped, then a click on View Icons must switch the window to
# icons.
LISTVIEW_MOUSE := mouse_move 95 -85;mouse_move 95 -85;mouse_move 70 0;\
    mouse_button 1;mouse_button 0;mouse_button 1;mouse_button 0;\
    $(PNGICONS_WAIT);$(PNGICONS_WAIT);$(PNGICONS_WAIT);\
    screendump $(LISTVIEW_PPM)-list.ppm;\
    mouse_move -498 23;mouse_button 1;mouse_button 0;\
    $(PNGICONS_WAIT);screendump $(LISTVIEW_PPM)-icons.ppm
check-listview: image $(LISTVIEW_HDF)
	rm -f $(LISTVIEW_PPM)-list.ppm $(LISTVIEW_PPM)-icons.ppm
	$(BOOT_CHECK) --no-startup --no-disk --hdf $(LISTVIEW_HDF) \
	    --keys "l o a d w b ret" \
	    --mouse-after "workbench: root window drawn" \
	    --mouse "$(LISTVIEW_MOUSE)" \
	    --absent "unimplemented LVO" --absent "panic:" \
	    "workbench: opened " " viewed by name" " viewed by icon"
	bash tools/log_order.sh build/serial.log \
	    "workbench: opened " " viewed by name" " viewed by icon"
	python3 -I tools/ppm_colours.py $(LISTVIEW_PPM)-list.ppm 999999@136,93 CCCCCC@147,93

# Boots a hard disk made from the Workbench 3.1 disk in DISK with the
# pictures mkpicdisk writes in Pics: Tile.png, a 16 by 16 pixel picture
# with an alpha channel, Photo.jpg and True.ilbm, a 24 plane picture of
# true colour. The prefs name Tile.png for the root window and Photo.jpg
# for the drawers; the first boot copies them over ENV:Sys/WBPattern.prefs
# and checks both load. Once the root window is drawn, a double click on
# the Workbench3.1 volume icon opens its window, which shows the drawers'
# picture, and after three seconds the screen is dumped to
# $(BUILD)/backdrops.ppm; the window's opening, which only the double click
# brings, keeps the check running until the dump is taken. The second boot
# copies Pictures.prefs there instead, which names True.ilbm for the root
# window and Tile.png for the drawers, and checks those.
BACKDROPS_PPM  := $(abspath $(BUILD))/backdrops.ppm
BACKDROPS_WAIT := mouse_move 0 0;mouse_move 0 0;mouse_move 0 0;mouse_move 0 0
BACKDROPS_MOUSE := mouse_move 95 -85;mouse_move 95 -85;mouse_move 70 0;\
    mouse_button 1;mouse_button 0;mouse_button 1;mouse_button 0;\
    $(BACKDROPS_WAIT);$(BACKDROPS_WAIT);$(BACKDROPS_WAIT);screendump $(BACKDROPS_PPM)
ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-backdrops: image $(BACKDROPS_HDF)
	rm -f $(BACKDROPS_PPM)
	$(BOOT_CHECK) --no-startup --no-disk --hdf $(BACKDROPS_HDF) \
	    --keys "c o p y spc d h 0 shift-dot p i c s shift-7 w b p a t t e r n dot p r e f s spc e n v shift-dot s y s shift-7 w b p a t t e r n dot p r e f s ret l o a d w b ret" \
	    --mouse-after "workbench: root window drawn" \
	    --mouse "$(BACKDROPS_MOUSE)" \
	    --absent "unimplemented LVO" --absent "copy failed" \
	    "workbench: backdrop picture DH0:Pics/Tile.png" \
	    "workbench: backdrop picture DH0:Pics/Photo.jpg" \
	    "workbench: root window drawn" \
	    "workbench: opened Workbench3.1"
	bash tools/log_order.sh build/serial.log \
	    "workbench: backdrop picture DH0:Pics/Tile.png" \
	    "workbench: backdrop picture DH0:Pics/Photo.jpg" \
	    "workbench: root window drawn" \
	    "workbench: opened Workbench3.1"
	@test -s $(BACKDROPS_PPM) || { echo "no screen dump in $(BACKDROPS_PPM)" >&2; exit 1; }
	$(BOOT_CHECK) --no-startup --no-disk --hdf $(BACKDROPS_HDF) \
	    --keys "c o p y spc d h 0 shift-dot p i c s shift-7 p i c t u r e s dot p r e f s spc e n v shift-dot s y s shift-7 w b p a t t e r n dot p r e f s ret l o a d w b ret" \
	    --absent "unimplemented LVO" --absent "copy failed" \
	    "workbench: backdrop picture DH0:Pics/True.ilbm" \
	    "workbench: backdrop picture DH0:Pics/Tile.png"
	bash tools/log_order.sh build/serial.log \
	    "workbench: backdrop picture DH0:Pics/True.ilbm" \
	    "workbench: backdrop picture DH0:Pics/Tile.png"
else
check-backdrops:
	@echo "set DISK=<path to a Workbench 3.1 .dms or .adf>" >&2; exit 1
endif

# Shows BigPics:Large.ilbm, 1024 by 768 pixels of five planes, with
# MultiView from the Workbench 3.1 disk in DISK, through the disk's own
# datatypes.library, picture.datatype and ilbm.datatype, on the default
# planar screen. The boot skips the Startup-Sequence and makes its LIBS:
# assign and AddDataTypes by hand. As soon as the window opens, which may
# be before the first layout is over, a key comes and the window is sized a
# hundred pixels narrower and sixty lower by its size gadget, with keys at
# once after, as the layout that follows starts; then it is sized back. Then
# the picture is scrolled five lines down and two columns right by the cursor
# keys, a second with the down arrow held, and a hundred pixels right by
# dragging the knob of the bottom scroller. Project/Save As then saves the
# picture as RAM:saved.ilbm through the file requester (the first Return
# moves the volume into its Drawer field, the second saves), and the close
# gadget ends MultiView. MultiView then shows RAM:saved.ilbm and, once that
# is closed, BigPics:Large.ilbm again, each just opened: the two screens
# must be the same. Hombre's own picture.datatype must have laid out the
# pictures and written the first. The screen is dumped to
# $(BUILD)/multiview-shrunk.ppm, multiview-shown.ppm (sized back),
# multiview-scrolled.ppm, multiview-saved.ppm (the saved picture) and
# multiview-original.ppm. No move runs into an edge of the screen:
# QEMU sums the moves the guest has not read yet, and a move into a corner
# and one out of it, summed, end in the corner.
MV_WAIT  := mouse_move 0 0;mouse_move 0 0;mouse_move 0 0;mouse_move 0 0
MV_DUMP  := screendump $(abspath $(BUILD))/multiview
MULTIVIEW_MOUSE := sendkey down;mouse_move 313 195;mouse_button 1;mouse_move -100 -47;\
    mouse_button 0;sendkey down;sendkey right;$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);\
    $(MV_DUMP)-shrunk.ppm;mouse_button 1;mouse_move 100 47;mouse_button 0;sendkey up;\
    $(MV_WAIT);$(MV_WAIT);$(MV_WAIT);$(MV_DUMP)-shown.ppm;\
    sendkey down;sendkey down;sendkey down;sendkey down;sendkey down;\
    sendkey right;sendkey right;$(MV_WAIT);\
    mouse_move -2 -10;mouse_button 1;$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);mouse_button 0;\
    $(MV_WAIT);mouse_move -451 10;mouse_button 1;mouse_move 50 0;mouse_move 50 0;\
    mouse_button 0;$(MV_WAIT);$(MV_DUMP)-scrolled.ppm;\
    mouse_move -260 -391;mouse_button 2;$(MV_WAIT);mouse_move 0 26;$(MV_WAIT);\
    mouse_button 0;$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);\
    sendkey r;sendkey a;sendkey m;sendkey shift-dot;\
    sendkey s;sendkey a;sendkey v;sendkey e;sendkey d;sendkey dot;sendkey i;sendkey l;\
    sendkey b;sendkey m;sendkey ret;$(MV_WAIT);sendkey ret;$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);\
    mouse_move -11 -13;mouse_button 1;mouse_button 0;$(MV_WAIT);$(MV_WAIT);\
    sendkey shift-s;sendkey y;sendkey s;sendkey shift-dot;sendkey u;sendkey t;sendkey i;\
    sendkey l;sendkey i;sendkey t;sendkey i;sendkey e;sendkey s;sendkey shift-7;sendkey m;\
    sendkey u;sendkey l;sendkey t;sendkey i;sendkey v;sendkey i;sendkey e;sendkey w;\
    sendkey spc;sendkey r;sendkey a;sendkey m;sendkey shift-dot;sendkey s;sendkey a;\
    sendkey v;sendkey e;sendkey d;sendkey dot;sendkey i;sendkey l;sendkey b;sendkey m;\
    sendkey ret;$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);\
    $(MV_DUMP)-saved.ppm;mouse_button 1;mouse_button 0;$(MV_WAIT);$(MV_WAIT);\
    sendkey shift-s;sendkey shift-y;sendkey shift-s;sendkey shift-dot;sendkey u;sendkey t;\
    sendkey i;sendkey l;sendkey i;sendkey t;sendkey i;sendkey e;sendkey s;sendkey shift-7;\
    sendkey m;sendkey u;sendkey l;sendkey t;sendkey i;sendkey v;sendkey i;sendkey e;\
    sendkey w;sendkey spc;sendkey b;sendkey i;sendkey g;sendkey p;sendkey i;sendkey c;\
    sendkey s;sendkey shift-dot;sendkey l;sendkey a;sendkey r;sendkey g;sendkey e;\
    sendkey dot;sendkey i;sendkey l;sendkey b;sendkey m;\
    sendkey ret;$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);$(MV_WAIT);\
    $(MV_DUMP)-original.ppm;mouse_button 1;mouse_button 0
ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-multiview: image $(MULTIVIEW_DISK) $(ADFTOOL)
	$(CHECK_DISK) DISK $(WB31_DISK) C/Assign C/AddDataTypes Utilities/MultiView Libs/datatypes.library \
	    Classes/DataTypes/ilbm.datatype Devs/DataTypes/ILBM
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --disk1 $(MULTIVIEW_DISK) \
	    --keys "a s s i g n spc l i b s shift-dot spc s y s shift-dot c l a s s e s spc a d d ret a d d d a t a t y p e s spc r e f r e s h spc q u i e t ret s y s shift-dot u t i l i t i e s shift-7 m u l t i v i e w spc b i g p i c s shift-dot l a r g e dot i l b m ret" \
	    --mouse-after "intuition: window Loading... opened" \
	    --mouse "$(MULTIVIEW_MOUSE)" \
	    --absent "nested too deep" --absent "unimplemented LVO" \
	    --absent "exec: no device" --absent "Unknown data type" \
	    --absent "intuition: input lost" --absent "picture.datatype: could not write" \
	    "volume: BigPics (OFS)" "m68k: C:adddatatypes returned 0" \
	    "m68k: running sys:utilities/multiview" "intuition: window Loading... opened" \
	    "picture.datatype: 1024x768x5 on 8 planes" \
	    "dos: process AsyncLayoutDaemon ended, returned 0" \
	    "mouse: down 1 at 633,505" "mouse: up 1 at 533,445" "mouse: down 1 at 533,445" \
	    "mouse: up 1 at 633,505" "mouse: down 1 at 631,492" "mouse: up 1 at 280,505" \
	    "mouse: down 2 at 20,5" "intuition: window Select File to Save to opened" \
	    "picture.datatype: wrote 1024x768x5" \
	    "mouse: down 1 at 9,21" "m68k: sys:utilities/multiview returned 0" \
	    "m68k: Sys:utilities/multiview returned 0" "m68k: SYS:utilities/multiview returned 0"
	bash tools/log_order.sh build/serial.log "intuition: window Loading... opened" \
	    "mouse: down 1 at 633,505" "mouse: up 1 at 533,445" \
	    "dos: process AsyncLayoutDaemon ended, returned 0" "mouse: up 1 at 633,505" \
	    "dos: process AsyncLayoutDaemon ended, returned 0" "mouse: down 1 at 631,492" \
	    "mouse: down 2 at 20,5" "picture.datatype: wrote 1024x768x5" \
	    "mouse: down 1 at 9,21" "m68k: sys:utilities/multiview returned 0" \
	    "picture.datatype: 1024x768x5 on 8 planes" "m68k: Sys:utilities/multiview returned 0" \
	    "picture.datatype: 1024x768x5 on 8 planes" "m68k: SYS:utilities/multiview returned 0"
	cmp $(BUILD)/multiview-saved.ppm $(BUILD)/multiview-original.ppm
else
check-multiview:
	@echo "set DISK=<path to a Workbench 3.1 .dms or .adf>" >&2; exit 1
endif

# Lists DEVS:DataTypes of the Workbench 3.1 disk in DISK, where the PNG,
# JPEG and ILBM24 descriptors Hombre keeps in memory show beside the disk's
# own, protected from writing and deleting. AddDataTypes REFRESH then reads
# them all, and MultiView still finds BigPics:Large.ilbm through the disk's
# ILBM descriptor; once its first layout is over, the close gadget ends it.
ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-datatypes: image $(MULTIVIEW_DISK) $(ADFTOOL)
	$(CHECK_DISK) DISK $(WB31_DISK) C/List C/Assign C/AddDataTypes Utilities/MultiView Libs/datatypes.library \
	    Classes/DataTypes/ilbm.datatype Devs/DataTypes/ILBM
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --disk1 $(MULTIVIEW_DISK) \
	    --keys "l i s t spc d e v s shift-dot d a t a t y p e s ret a s s i g n spc l i b s shift-dot spc s y s shift-dot c l a s s e s spc a d d ret a d d d a t a t y p e s spc r e f r e s h spc q u i e t ret s y s shift-dot u t i l i t i e s shift-7 m u l t i v i e w spc b i g p i c s shift-dot l a r g e dot i l b m ret" \
	    --mouse-after "dos: process AsyncLayoutDaemon ended, returned 0" \
	    --mouse "mouse_move -311 -183;mouse_button 1;mouse_button 0" \
	    --absent "Unknown data type" --absent "unimplemented LVO" \
	    --absent "exec: calls into 68000 code nested too deep" \
	    "ILBM                         138 ----rwed" \
	    "ILBM24                       146 ----r-e-" \
	    "PNG                           92 ----r-e-" \
	    "JPEG                          88 ----r-e-" \
	    "m68k: C:list returned 0" "m68k: C:adddatatypes returned 0" \
	    "intuition: window Loading... opened" \
	    "dos: process AsyncLayoutDaemon ended, returned 0" \
	    "mouse: down 1 at 9,21" "m68k: sys:utilities/multiview returned 0"
else
check-datatypes:
	@echo "set DISK=<path to a Workbench 3.1 .dms or .adf>" >&2; exit 1
endif

# Shows Images:Gradient.png and Images:Photo.jpg with MultiView, one run
# each, through Hombre's png.datatype and jpeg.datatype and the disk's own
# datatypes.library. The boot skips the Startup-Sequence and makes its LIBS:
# assign and AddDataTypes by hand. Once the picture's first layout is over,
# the close gadget ends MultiView and its return value is checked, beside
# the datatype's load line and the picture.datatype layout line.
ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-image-datatypes: image $(IMAGETYPES_DISK) $(ADFTOOL)
	$(CHECK_DISK) DISK $(WB31_DISK) C/Assign C/AddDataTypes Utilities/MultiView Libs/datatypes.library
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --disk1 $(IMAGETYPES_DISK) \
	    --keys "a s s i g n spc l i b s shift-dot spc s y s shift-dot c l a s s e s spc a d d ret a d d d a t a t y p e s spc r e f r e s h spc q u i e t ret s y s shift-dot u t i l i t i e s shift-7 m u l t i v i e w spc i m a g e s shift-dot g r a d i e n t dot p n g ret" \
	    --mouse-after "dos: process AsyncLayoutDaemon ended, returned 0" \
	    --mouse "mouse_move -311 -183;mouse_button 1;mouse_button 0" \
	    --absent "nested too deep" --absent "unimplemented LVO" \
	    --absent "Unknown data type" --absent "png.datatype: could not load" \
	    --absent "exec: FreeMem of" \
	    "volume: Images (OFS)" "m68k: C:adddatatypes returned 0" \
	    "m68k: running sys:utilities/multiview" "intuition: window Loading... opened" \
	    "png.datatype: 640x480 loaded" "picture.datatype: 640x480x24 on 8 planes" \
	    "mouse: down 1 at 9,21" "m68k: sys:utilities/multiview returned 0"
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --disk1 $(IMAGETYPES_DISK) \
	    --keys "a s s i g n spc l i b s shift-dot spc s y s shift-dot c l a s s e s spc a d d ret a d d d a t a t y p e s spc r e f r e s h spc q u i e t ret s y s shift-dot u t i l i t i e s shift-7 m u l t i v i e w spc i m a g e s shift-dot p h o t o dot j p g ret" \
	    --mouse-after "dos: process AsyncLayoutDaemon ended, returned 0" \
	    --mouse "mouse_move -311 -183;mouse_button 1;mouse_button 0" \
	    --absent "nested too deep" --absent "unimplemented LVO" \
	    --absent "Unknown data type" --absent "jpeg.datatype: could not load" \
	    --absent "exec: FreeMem of" \
	    "volume: Images (OFS)" "m68k: C:adddatatypes returned 0" \
	    "m68k: running sys:utilities/multiview" "intuition: window Loading... opened" \
	    "jpeg.datatype: 41x33 loaded" "picture.datatype: 41x33x24 on 8 planes" \
	    "mouse: down 1 at 9,21" "m68k: sys:utilities/multiview returned 0"
else
check-image-datatypes:
	@echo "set DISK=<path to a Workbench 3.1 .dms or .adf>" >&2; exit 1
endif

# Shows Images:Gradient.png with MultiView, saves it through Project/Save As
# to RAM:saved.ilbm (the first Return moves the volume into the requester's
# Drawer field, the second saves), and shows the saved file with a second
# MultiView run, which datatypes.library gives to ilbm24.datatype through
# the ILBM24 descriptor. The two screens, before the window is closed and
# after the saved file is shown, must be the same below the title bar,
# which names the file: the bottom 740 of the 800 rows of 1280 pixels.
SAVE24_WAIT := mouse_move 0 0;mouse_move 0 0;mouse_move 0 0
SAVE24_DUMP := screendump $(abspath $(BUILD))/save24
SAVE24_MOUSE := mouse_move -300 -196;mouse_button 2;\
    $(SAVE24_WAIT);mouse_move 0 26;$(SAVE24_WAIT);mouse_button 0;\
    $(SAVE24_WAIT);$(SAVE24_WAIT);$(SAVE24_WAIT);\
    sendkey r;sendkey a;sendkey m;sendkey shift-dot;\
    sendkey s;sendkey a;sendkey v;sendkey e;sendkey d;sendkey dot;sendkey i;sendkey l;\
    sendkey b;sendkey m;sendkey ret;$(SAVE24_WAIT);sendkey ret;\
    $(SAVE24_WAIT);$(SAVE24_WAIT);$(SAVE24_WAIT);$(SAVE24_WAIT);\
    $(SAVE24_WAIT);$(SAVE24_WAIT);$(SAVE24_WAIT);$(SAVE24_WAIT);\
    mouse_move -11 -13;$(SAVE24_WAIT);$(SAVE24_DUMP)-png.ppm;\
    mouse_button 1;mouse_button 0;$(SAVE24_WAIT);$(SAVE24_WAIT);\
    sendkey shift-s;sendkey y;sendkey s;sendkey shift-dot;sendkey u;sendkey t;sendkey i;\
    sendkey l;sendkey i;sendkey t;sendkey i;sendkey e;sendkey s;sendkey shift-7;sendkey m;\
    sendkey u;sendkey l;sendkey t;sendkey i;sendkey v;sendkey i;sendkey e;sendkey w;\
    sendkey spc;sendkey r;sendkey a;sendkey m;sendkey shift-dot;sendkey s;sendkey a;\
    sendkey v;sendkey e;sendkey d;sendkey dot;sendkey i;sendkey l;sendkey b;sendkey m;\
    sendkey ret;$(SAVE24_WAIT);$(SAVE24_WAIT);$(SAVE24_WAIT);$(SAVE24_WAIT);\
    $(SAVE24_WAIT);$(SAVE24_WAIT);$(SAVE24_WAIT);$(SAVE24_WAIT);\
    $(SAVE24_DUMP)-saved.ppm;mouse_button 1;mouse_button 0
ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-save24: image $(IMAGETYPES_DISK) $(ADFTOOL)
	$(CHECK_DISK) DISK $(WB31_DISK) C/Assign C/AddDataTypes Utilities/MultiView Libs/datatypes.library
	rm -f $(BUILD)/save24-png.ppm $(BUILD)/save24-saved.ppm
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --disk1 $(IMAGETYPES_DISK) \
	    --keys "a s s i g n spc l i b s shift-dot spc s y s shift-dot c l a s s e s spc a d d ret a d d d a t a t y p e s spc r e f r e s h spc q u i e t ret s y s shift-dot u t i l i t i e s shift-7 m u l t i v i e w spc i m a g e s shift-dot g r a d i e n t dot p n g ret" \
	    --mouse-after "dos: process AsyncLayoutDaemon ended, returned 0" \
	    --mouse "$(SAVE24_MOUSE)" \
	    --absent "nested too deep" --absent "unimplemented LVO" \
	    --absent "Unknown data type" --absent "picture.datatype: could not write" \
	    --absent "ilbm24.datatype: could not load" --absent "exec: FreeMem of" \
	    "volume: Images (OFS)" "m68k: C:adddatatypes returned 0" \
	    "m68k: running sys:utilities/multiview" "intuition: window Loading... opened" \
	    "png.datatype: 640x480 loaded" "picture.datatype: 640x480x24 on 8 planes" \
	    "picture.datatype: wrote 640x480x24" \
	    "ilbm24.datatype: 640x480 loaded" "picture.datatype: 640x480x24 on 8 planes" \
	    "m68k: sys:utilities/multiview returned 0" \
	    "m68k: Sys:utilities/multiview returned 0"
	bash tools/log_order.sh build/serial.log \
	    "png.datatype: 640x480 loaded" \
	    "picture.datatype: 640x480x24 on 8 planes" \
	    "picture.datatype: wrote 640x480x24" \
	    "ilbm24.datatype: 640x480 loaded" \
	    "picture.datatype: 640x480x24 on 8 planes"
	tail -c 2841600 $(BUILD)/save24-png.ppm > $(BUILD)/save24-png.body
	tail -c 2841600 $(BUILD)/save24-saved.ppm | cmp $(BUILD)/save24-png.body -
else
check-save24:
	@echo "set DISK=<path to a Workbench 3.1 .dms or .adf>" >&2; exit 1
endif

# Marks an area of Images:Gradient.png with MultiView and copies it with
# Edit/Copy to clipboard unit 0, then shows RAM:Clipboards/0 with a second
# MultiView run. The boot skips the Startup-Sequence, makes the LIBS:
# assign and adds the datatypes, assigns CLIPS: to RAM:Clipboards for the
# disk's clipboard.device, and opens the picture. The pointer starts in the
# middle of the screen and moves on an 800-row grid, two units a count, so on
# the 640x512 screen a count moves it 1.28 rows and only some rows are
# reached. On the menu bar the Project title is hit at 20,5; its 56-pixel
# name with 8 columns either side is 72 pixels from the bar's 4-pixel inset,
# so Edit comes next and is hit at 80,5. Edit's first item, Mark, is released at
# 80,23 and its second, Copy, at 80,32.
# Mark is chosen, a rectangle is dragged from 100,149 to 300,249 (200 by
# 100 pixels, the end corner left out), Copy is chosen, which the disk's
# clipboard.device writes to CLIPS:0 once its unit's last opener closes
# it, and the window's close gadget at 9,21 ends MultiView. With the shell
# back, the directory is listed and the second MultiView command is typed
# to show RAM:Clipboards/0. The copied ILBM must say 200 by 100 pixels in
# both the copy line and the load line of the second run. The same close
# gadget then ends that run too, typed as Sys: to tell it apart.
COPY_WAIT := mouse_move 0 0;mouse_move 0 0;mouse_move 0 0
COPY_MOUSE := $(COPY_WAIT);mouse_move -300 -196;mouse_button 2;\
    $(COPY_WAIT);mouse_move 60 0;$(COPY_WAIT);mouse_move 0 14;$(COPY_WAIT);\
    mouse_button 0;$(COPY_WAIT);$(COPY_WAIT);$(COPY_WAIT);\
    mouse_move 20 99;mouse_button 1;$(COPY_WAIT);\
    mouse_move 200 78;$(COPY_WAIT);$(COPY_WAIT);mouse_button 0;\
    $(COPY_WAIT);$(COPY_WAIT);$(COPY_WAIT);\
    mouse_move -280 -191;mouse_button 2;\
    $(COPY_WAIT);mouse_move 60 0;$(COPY_WAIT);mouse_move 0 21;$(COPY_WAIT);\
    mouse_button 0;$(COPY_WAIT);$(COPY_WAIT);$(COPY_WAIT);\
    mouse_move -71 -8;mouse_button 1;mouse_button 0;\
    $(COPY_WAIT);$(COPY_WAIT);$(COPY_WAIT);\
    sendkey l;sendkey i;sendkey s;sendkey t;sendkey spc;sendkey r;sendkey a;sendkey m;\
    sendkey shift-dot;sendkey c;sendkey l;sendkey i;sendkey p;sendkey b;sendkey o;\
    sendkey a;sendkey r;sendkey d;sendkey s;sendkey ret;$(COPY_WAIT);$(COPY_WAIT);\
    sendkey shift-s;sendkey y;sendkey s;sendkey shift-dot;sendkey u;sendkey t;sendkey i;\
    sendkey l;sendkey i;sendkey t;sendkey i;sendkey e;sendkey s;sendkey shift-7;\
    sendkey m;sendkey u;sendkey l;sendkey t;sendkey i;sendkey v;sendkey i;sendkey e;\
    sendkey w;sendkey spc;sendkey r;sendkey a;sendkey m;sendkey shift-dot;\
    sendkey c;sendkey l;sendkey i;sendkey p;sendkey b;sendkey o;sendkey a;sendkey r;\
    sendkey d;sendkey s;sendkey shift-7;sendkey 0;sendkey ret;\
    $(COPY_WAIT);$(COPY_WAIT);$(COPY_WAIT);$(COPY_WAIT);\
    $(COPY_WAIT);$(COPY_WAIT);$(COPY_WAIT);$(COPY_WAIT);\
    mouse_button 1;mouse_button 0
ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-copy: image $(IMAGETYPES_DISK) $(ADFTOOL)
	$(CHECK_DISK) DISK $(WB31_DISK) C/List C/Assign C/AddDataTypes Utilities/MultiView Libs/datatypes.library \
	    Devs/clipboard.device
	$(BOOT_CHECK) --no-startup --disk "$$DISK" --disk1 $(IMAGETYPES_DISK) \
	    --keys "a s s i g n spc l i b s shift-dot spc s y s shift-dot c l a s s e s spc a d d ret a d d d a t a t y p e s spc r e f r e s h spc q u i e t ret a s s i g n spc c l i p s shift-dot spc r a m shift-dot c l i p b o a r d s ret s y s shift-dot u t i l i t i e s shift-7 m u l t i v i e w spc i m a g e s shift-dot g r a d i e n t dot p n g ret" \
	    --mouse-after "dos: process AsyncLayoutDaemon ended, returned 0" \
	    --mouse "$(COPY_MOUSE)" \
	    --absent "nested too deep" --absent "unimplemented LVO" \
	    --absent "Unknown data type" --absent "exec: no device" \
	    --absent "picture.datatype: could not write" \
	    --absent "ilbm24.datatype: could not load" --absent "exec: FreeMem of" \
	    "volume: Images (OFS)" "m68k: C:adddatatypes returned 0" \
	    "m68k: running sys:utilities/multiview" "intuition: window Loading... opened" \
	    "png.datatype: 640x480 loaded" "picture.datatype: 640x480x24 on 8 planes" \
	    "picture.datatype: copied 200x100x24" \
	    "ilbm24.datatype: 200x100 loaded" "picture.datatype: 200x100x24 on 8 planes" \
	    "mouse: down 2 at 20,5" "mouse: down 1 at 100,149" "mouse: up 1 at 300,249" \
	    "m68k: sys:utilities/multiview returned 0" \
	    "m68k: Sys:utilities/multiview returned 0"
	bash tools/log_order.sh build/serial.log \
	    "png.datatype: 640x480 loaded" \
	    "picture.datatype: 640x480x24 on 8 planes" \
	    "picture.datatype: copied 200x100x24" \
	    "ilbm24.datatype: 200x100 loaded" \
	    "picture.datatype: 200x100x24 on 8 planes"
else
check-copy:
	@echo "set DISK=<path to a Workbench 3.1 .dms or .adf>" >&2; exit 1
endif

# The archive boot check's fixtures: the LHA archive of the tree and an LZX
# archive the test writer makes, each in the ARCHIVES/ drawer of an image of
# the check's own, rebuilt only when an input changes.
CHECK_ARCHIVES_IMAGE := $(BUILD)/check-archives.img
LZX_CHECK_FIXTURE    := $(BUILD)/lzx-check.lzx
LHA_CHECK_FIXTURE    := tests/fixtures/lha/lha_amiga_122/subdir.lzh
LZX_FIXTURE_TOOL     := $(BUILD)/tools/lzx_fixture

$(LZX_CHECK_FIXTURE): $(LZX_FIXTURE_TOOL)
	$< $@

$(CHECK_ARCHIVES_IMAGE): $(LOADER) $(KERNEL) tools/make_image.sh $(FIRMWARE_OK) \
        $(LHA_CHECK_FIXTURE) $(LZX_CHECK_FIXTURE)
	tools/make_image.sh --firmware $(FIRMWARE_DIR) --archive LH0 $(LHA_CHECK_FIXTURE) \
	    --archive LZ0 $(LZX_CHECK_FIXTURE) $@ $(LOADER) $(KERNEL)

# Archives mounted from ARCHIVES/ on the boot volume, read and written
# through the Workbench disk's own commands: the listing, a copy out, a
# file made in an archive, a delete in it and a member of the LZX archive's
# merged group, the results landing on a blank partition for the host to
# read. Needs DISK=<a Workbench 3.1 .dms or .adf> for C:List, C:Copy and
# C:Delete.
ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-archives: image $(CHECK_ARCHIVES_IMAGE) $(TEST_HDF) $(ADFTOOL) $(LZX_FIXTURE_TOOL)
	$(CHECK_DISK) DISK $(WB31_DISK) C/List C/Copy C/Delete
	mkdir -p $(BUILD)/lzx-expect
	$(LZX_FIXTURE_TOOL) $(BUILD)/lzx-expect.lzx $(BUILD)/lzx-expect
	cp $(TEST_HDF) $(BUILD)/archives-check.hdf
	$(BOOT_CHECK) --image $(notdir $(CHECK_ARCHIVES_IMAGE)) --no-startup --disk "$$DISK" \
	    --hdf $(BUILD)/archives-check.hdf \
	    --keys "$$(tools/keys_of.sh \
	        'list >dh0:l0 lh0: all' \
	        'copy lh0:subdir/subdir2/hello.txt dh0:h' \
	        'echo hej >lh0:note' \
	        'copy lh0:note dh0:n' \
	        'delete lh0:subdir/subdir2/hello.txt' \
	        'list >dh0:l1 lh0: all' \
	        'copy lz0:merged/one.txt dh0:z')" \
	    --absent "CRC error" --absent "unimplemented LVO" --absent "exec: FreeMem of" \
	    "archive: LH0: mounted" "archive: LZ0: mounted" \
	    "m68k: C:list returned 0" "m68k: C:copy returned 0" \
	    "shell: builtin echo returned 0" "m68k: C:delete returned 0"
	test "$$($(ADFTOOL) cat $(BUILD)/archives-check.hdf h)" = "hello world"
	test "$$($(ADFTOOL) cat $(BUILD)/archives-check.hdf n)" = "hej"
	$(ADFTOOL) cat $(BUILD)/archives-check.hdf z > $(BUILD)/archives-check.z
	cmp $(BUILD)/archives-check.z $(BUILD)/lzx-expect/merged_one.txt
	$(ADFTOOL) cat $(BUILD)/archives-check.hdf l0 | grep -qi 'hello.txt'
	! $(ADFTOOL) cat $(BUILD)/archives-check.hdf l1 | grep -qi 'hello.txt'
	$(ADFTOOL) cat $(BUILD)/archives-check.hdf l1 | grep -qi 'note'
else
check-archives:
	@echo "set DISK=<path to a Workbench 3.1 .dms or .adf>" >&2; exit 1
endif

# An archive with one damaged byte in a stored file: reading the file has
# to put "archive: LH0: subdir/subdir2/hello.txt: CRC error" in the log, which is what the
# other archive checks' --absent "CRC error" watches for. Needs DISK=<a
# Workbench 3.1 .dms or .adf> for C:Copy.
CHECK_DAMAGE_IMAGE   := $(BUILD)/check-archives-damage.img
CHECK_DAMAGE_FIXTURE := $(BUILD)/damaged.lzh

$(CHECK_DAMAGE_FIXTURE): $(LHA_CHECK_FIXTURE)
	python3 -I -c 'import sys; d = bytearray(open(sys.argv[1], "rb").read()); \
	    d[d.rindex(b"hello")] ^= 1; open(sys.argv[2], "wb").write(d)' $< $@

$(CHECK_DAMAGE_IMAGE): $(LOADER) $(KERNEL) tools/make_image.sh $(FIRMWARE_OK) \
        $(CHECK_DAMAGE_FIXTURE)
	tools/make_image.sh --firmware $(FIRMWARE_DIR) --archive LH0 $(CHECK_DAMAGE_FIXTURE) \
	    $@ $(LOADER) $(KERNEL)

ifneq ($(and $(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-archives-damage: image $(CHECK_DAMAGE_IMAGE) $(TEST_HDF) $(ADFTOOL)
	$(CHECK_DISK) DISK $(WB31_DISK) C/Copy
	cp $(TEST_HDF) $(BUILD)/archives-damage.hdf
	$(BOOT_CHECK) --image $(notdir $(CHECK_DAMAGE_IMAGE)) --no-startup --disk "$$DISK" \
	    --hdf $(BUILD)/archives-damage.hdf \
	    --keys "$$(tools/keys_of.sh 'copy lh0:subdir/subdir2/hello.txt dh0:h')" \
	    --absent "panic:" --absent "unimplemented LVO" \
	    "archive: LH0: mounted" "archive: LH0: subdir/subdir2/hello.txt: CRC error"
else
check-archives-damage:
	@echo "set DISK=<path to a Workbench 3.1 .dms or .adf>" >&2; exit 1
endif

# A demo played from an LHA volume: the archive is LH0: on an image of the
# check's own, AGA and the 68020 are chosen on F12 as for a demo on a hard
# disk, and the demo is started from LH0:. The screenshots land in
# $(BUILD)/nexus7-shots; the last one has to hold many colours. Needs
# LH0=<an archive with a Nexus7 program in it>; DISK defaults to the test
# disk. MAX_SPEED=1 also ticks the maximum speed box on the Hardware
# tab, so the demo runs as fast as the host; without it it runs at an
# A1200's speed.
CHECK_NEXUS7_IMAGE := $(BUILD)/check-nexus7.img

ifneq ($(strip $(LH0)),)
# The archive path reaches the recipe through the exported LH0, so a quote
# or a space in it breaks nothing.
$(CHECK_NEXUS7_IMAGE): $(LOADER) $(KERNEL) tools/make_image.sh $(FIRMWARE_OK) FORCE
	tools/make_image.sh --firmware $(FIRMWARE_DIR) --archive LH0 "$$LH0" $@ $(LOADER) $(KERNEL)

check-nexus7: image $(TEST_DISK) $(CHECK_NEXUS7_IMAGE)
	rm -f $(BUILD)/nexus7-shots/*.ppm
	MAX_SPEED=$(MAX_SPEED) tools/check_nexus7.sh $(notdir $(CHECK_NEXUS7_IMAGE)) \
	    $(TEST_DISK) $(BUILD)/nexus7-shots 'lh0:nexus7'
else
check-nexus7:
	@echo "set LH0=<an LHA archive holding Nexus7>" >&2; exit 1
endif

# A boot block game disk: Toki boots with the default chip set, processor
# and floppy speed, its cracktro's scroller has to stay clean, space has to
# start the game, and the log has to be free of panics. The screenshots
# land in $(BUILD)/toki-shots. Needs TOKI=<a Toki disk image, .adf>.
# MAX_SPEED=1 attaches $(MAX_SPEED_PREFS_HDF) through MAX_SPEED_HDF, so the
# game runs as fast as the host; without it it runs at an A500's speed.
ifneq ($(strip $(TOKI)),)
check-toki: image $(if $(filter 1,$(MAX_SPEED)),$(MAX_SPEED_PREFS_HDF))
	rm -f $(BUILD)/toki-shots/*.ppm
	MAX_SPEED=$(MAX_SPEED) MAX_SPEED_HDF=$(MAX_SPEED_PREFS_HDF) \
	    tools/check_toki.sh $(notdir $(IMAGE)) "$$TOKI" $(BUILD)/toki-shots
else
check-toki:
	@echo "set TOKI=<a Toki disk image, .adf>" >&2; exit 1
endif

# A real LZX archive of merged groups as LZ0: through the Workbench disk's
# commands: the whole listing, a file out of the middle of a group, a file
# made in the volume, a file there replaced by another, then E on the
# Disks tab's row of the volume. The listing has to name every entry lsar
# lists, and the files read back byte for byte as unar extracts them. Needs
# LZ0=<an LZX archive with xad/Libs/xadmaster.library, xad/Install and
# xad/xadmaster060.readme in it> and DISK=<a Workbench 3.1 .dms or .adf>.
CHECK_ARCHIVES_REAL_IMAGE := $(BUILD)/check-archives-real.img

ifneq ($(and $(strip $(LZ0)),$(filter command line environment override,$(origin DISK)),$(strip $(DISK))),)
check-archives-real: image $(TEST_HDF) $(ADFTOOL)
	$(CHECK_DISK) DISK $(WB31_DISK) C/List C/Copy
	tools/make_image.sh --firmware $(FIRMWARE_DIR) --archive LZ0 "$$LZ0" \
	    $(CHECK_ARCHIVES_REAL_IMAGE) $(LOADER) $(KERNEL)
	mkdir -p $(BUILD)/archives-real-expect
	unar -q -f -D -o $(BUILD)/archives-real-expect "$$LZ0" > /dev/null
	lsar "$$LZ0" 2> /dev/null | sed 1d > $(BUILD)/archives-real.names
	cp $(TEST_HDF) $(BUILD)/archives-real.hdf
	$(BOOT_CHECK) --image $(notdir $(CHECK_ARCHIVES_REAL_IMAGE)) --no-startup --disk "$$DISK" \
	    --hdf $(BUILD)/archives-real.hdf --timeout 120 \
	    --keys "$$(tools/keys_of.sh \
	        'list >dh0:x lz0: all' \
	        'copy lz0:xad/xadmaster060.readme dh0:r' \
	        'copy lz0:xad/Libs/xadmaster.library dh0:l' \
	        'echo hej >lz0:xad/note' \
	        'copy lz0:xad/note dh0:n' \
	        'copy dh0:n lz0:xad/Install' \
	        'copy lz0:xad/Install dh0:i' \
	        'cd ram:') f12 5 down down down down e" \
	    --absent "CRC error" --absent "unimplemented LVO" --absent "exec: FreeMem of" \
	    --absent "panic:" \
	    "archive: LZ0: mounted" "m68k: C:list returned 0" "m68k: C:copy returned 0" \
	    "shell: builtin echo returned 0" "archive: LZ0: unmounted"
	$(ADFTOOL) cat $(BUILD)/archives-real.hdf x > $(BUILD)/archives-real.list
	python3 -I tools/archive_listing_check.py $(BUILD)/archives-real.list $(BUILD)/archives-real.names
	$(ADFTOOL) cat $(BUILD)/archives-real.hdf r | cmp - $(BUILD)/archives-real-expect/xad/xadmaster060.readme
	$(ADFTOOL) cat $(BUILD)/archives-real.hdf l | cmp - $(BUILD)/archives-real-expect/xad/Libs/xadmaster.library
	test "$$($(ADFTOOL) cat $(BUILD)/archives-real.hdf n)" = "hej"
	test "$$($(ADFTOOL) cat $(BUILD)/archives-real.hdf i)" = "hej"
else
check-archives-real:
	@echo "set LZ0=<an LZX archive> and DISK=<a Workbench 3.1 .dms or .adf>" >&2; exit 1
endif

# The Disks tab with an archive on the boot volume: the tab opens, the browser
# finds the archive in ARCHIVES/LH0 on BOOT:, mounts it a second time as LH1,
# and E unmounts it again. Then a shell sits in LH0:, so E on its row has to
# wait ("eject LH0: waiting"), and the unmount goes through once the shell
# leaves. The image holds the LHA fixture of the tree as ARCHIVES/LH0 only.
CHECK_ARCHIVES_MONITOR_IMAGE := $(BUILD)/check-archives-monitor.img

$(CHECK_ARCHIVES_MONITOR_IMAGE): $(LOADER) $(KERNEL) tools/make_image.sh $(FIRMWARE_OK) \
        $(LHA_CHECK_FIXTURE)
	tools/make_image.sh --firmware $(FIRMWARE_DIR) --archive LH0 $(LHA_CHECK_FIXTURE) \
	    $@ $(LOADER) $(KERNEL)

check-archives-monitor: image $(CHECK_ARCHIVES_MONITOR_IMAGE) $(TEST_DISK)
	$(BOOT_CHECK) --image $(notdir $(CHECK_ARCHIVES_MONITOR_IMAGE)) --disk $(TEST_DISK) \
	    --keys "f12 5 end ret ret ret ret ret e f12 $$(tools/keys_of.sh 'cd lh0:') f12 5 down down down down e f12 $$(tools/keys_of.sh 'cd ram:')" \
	    --absent "panic:" --absent "CRC error" \
	    "archive: LH0: mounted" "monitor: tab disks" \
	    "monitor: mount BOOT:ARCHIVES/LH0/subdir.lzh" "archive: LH1: mounted" \
	    "monitor: unmount LH1" "archive: LH1: unmounted" \
	    "archive: eject LH0: waiting" "archive: LH0: unmounted"

# Host unit tests: every tests/test_*.cpp is its own program, built with the
# host compiler under the sanitizers and run in turn.
HOSTCXX      := g++
HOSTCXXFLAGS := -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
                -fno-sanitize-recover=undefined -Icommon -Ikernel -I. -Itools -I$(BUILD) \
                $(LWIP_INCLUDES) -MMD -MP
HOSTCC       := gcc
HOSTCFLAGS   := -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined \
                -fno-sanitize-recover=undefined -MMD -MP

# The port's C++ includes lwIP's headers, which the shared common/ rules know
# nothing of; its objects alone add the include path.
$(BUILD)/common/net/%.o: KCXXFLAGS += $(LWIP_INCLUDES)
$(BUILD)/host/common/net/%.o: HOSTCXXFLAGS += $(LWIP_INCLUDES)
# The dev link drives lwIP's raw API, in every kernel variant.
%/kernel/devlink.o: KCXXFLAGS += $(LWIP_INCLUDES)

TEST_SRC     := $(wildcard tests/test_*.cpp)
TEST_BIN     := $(TEST_SRC:tests/%.cpp=$(BUILD)/tests/%)

$(BUILD)/host/common/%.o: common/%.cpp | $(THEME_STAMP)
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) -c $< -o $@

$(BUILD)/tests/%: tests/%.cpp $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) \
        $(MONO_HOBJ) $(LHASA_HOBJ) | $(THEME_STAMP) $(COMMIT_HEADER)
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) $< $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ) -o $@

# The patch interface header is C: its check is compiled as C and linked in.
$(BUILD)/host/tests/abi_c_check.o: tests/abi_c_check.c common/abi/hombre_patch.h
	@mkdir -p $(@D)
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Icommon -c $< -o $@

$(BUILD)/tests/test_patch_abi: tests/test_patch_abi.cpp $(BUILD)/host/tests/abi_c_check.o \
        $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ)
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) $< $(BUILD)/host/tests/abi_c_check.o $(COMMON_HOBJ) \
	    $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ) -o $@

# The proof that a theme is a folder and nothing else: the fixture themes of
# tests/fixtures/themes (three themes, two pages) join the shipped four in a
# build of their own, which runs the tests that hold theme facts, the system
# tests and the fixture test, and links the kernel image. No file outside the
# fixtures and this target is made for them.
THEME_EXTRA_TESTS := test_chrome_theme test_chrome_pixels test_monitor_prefs \
                     test_monitor_store test_monitor_themes test_clicktab test_nine_slice \
                     test_chrome_pictures test_monitor_pens test_monitor_pages test_monitor_view \
                     test_intuition test_intuition_requester
THEME_EXTRA_BIN   := $(THEME_EXTRA_TESTS:%=$(BUILD)/tests/%) $(BUILD)/tests/test_extra_themes

# The fixture test lies outside the tests/test_*.cpp glob: it names the
# fixture themes, which only the build above has.
$(BUILD)/tests/test_extra_themes: tests/fixtures/test_extra_themes.cpp $(COMMON_HOBJ) \
        $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ) | $(THEME_STAMP)
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) $< $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ) -o $@

.PHONY: check-theme-extra theme-extra-run
check-theme-extra:
	$(MAKE) BUILD=build/theme-extra EXTRA_THEMES=tests/fixtures/themes theme-extra-run

theme-extra-run: theme-check $(THEME_EXTRA_BIN) image
	@for t in $(THEME_EXTRA_BIN); do $$t || exit 1; done

# Times the chip set's display stage by stage with the kernel's flags and
# mem* routines. It lies outside the tests/test_*.cpp glob: it measures and
# does not pass or fail.
BENCH_FLAGS := -std=c++23 -O2 -mno-sse -mno-mmx -fno-exceptions -fno-rtti \
               -ffunction-sections -fdata-sections -Wall -Wextra -Werror $(KMEMFLAGS)
BENCH_SRC   := tests/bench_chipset.cpp $(wildcard common/hardware/*.cpp) common/mem.cpp

.PHONY: bench-chipset
bench-chipset: | $(THEME_STAMP)
	@mkdir -p $(BUILD)/bench
	$(HOSTCXX) $(BENCH_FLAGS) -Wl,--gc-sections -Icommon -Ikernel -I. -I$(BUILD) \
	    $(BENCH_SRC) -o $(BUILD)/bench/bench_chipset
	$(BUILD)/bench/bench_chipset

# The test of the test disk needs the disk itself, which it finds through
# the environment.
test: check-patching check-layers theme-check check-devlink-tool $(TEST_BIN) $(TEST_DISK)
	@for t in $(TEST_BIN); do HOMBRE_TEST_DISK="$(TEST_DISK)" $$t || exit 1; done

# The PC side of the dev link, against the same published vectors as the
# kernel's.
check-devlink-tool:
	python3 -I tests/devlink_tool_test.py

# Pairing and ping over QEMU's user networking: the first boot pairs from
# the PC, the second proves the key, the on state and the peer stayed on the
# boot stick. The last boots without a disk: the run sent at the sad disk
# starts the system for it, and the program finds no library on a disk;
# the monitor's window holds that start back until it is closed. A disk
# inserted at the sad disk boots without that start, and one inserted in
# DF1: of the running system is read through dos. The commands are a
# second apart, as the link refuses a connection that follows the last one
# too closely. A machine stopped by a failure still answers: its log is
# read, a program is refused, and a kernel sent over the link starts.
#
# Then the kernel slot: a kernel installed over the link boots after a
# reset, from the slot, under UEFI and BIOS. A kernel the checks refuse
# leaves the slot alone, a cleared slot and one whose ELF was changed are
# passed over for KERNEL.ELF, and so is one a reset cut while it was
# written. Last, under BIOS, a kernel larger than the running one is
# started over the link without a reset, restarted warm from the file it
# was sent as, saved from there to the slot, and started from it by the
# loader after a reset.
DEVLINK_PORT ?= 16510
DEVLINK_TOOL := python3 -I tools/devlink.py --config $(BUILD)/devlink-pc
# The CRC-32 of a file, as Hombre's WELCOME carries it, and its size.
file_crc = $(shell python3 -I -c 'import sys, zlib; print("%08x" % zlib.crc32(open(sys.argv[1], "rb").read()))' $(1))
file_size = $(shell stat -c %s $(1))
# Pings until Hombre says it runs the kernel in the file. Until the running
# kernel's CRC is worked out, a few seconds into a boot, it says zeros.
devlink_runs = (for i in {1..30}; do $(DEVLINK_TOOL) ping | grep -q 'crc $(call file_crc,$(1)),' && exit 0; sleep 1; done; exit 1)
# Changes one byte of the ELF in HOMBRE.KRN on the stick image $(1).
define devlink_spoil_slot
	mcopy -n -i $(1)@@1048576 ::/HOMBRE.KRN $(BUILD)/devlink-krn.bin
	python3 -I -c 'import sys; p = sys.argv[1]; b = bytearray(open(p, "rb").read()); b[4096] ^= 0xFF; open(p, "wb").write(b)' $(BUILD)/devlink-krn.bin
	mcopy -o -i $(1)@@1048576 $(BUILD)/devlink-krn.bin ::/HOMBRE.KRN
	rm -f $(BUILD)/devlink-krn.bin
endef
# Pairs a PC named test-pc over the link from the boot stick, leaving the
# paired stick in devlink-stick.img.
define devlink_pair
	rm -f $(BUILD)/devlink-pc/key $(BUILD)/devlink-pc/hosts
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --keys "f12 3 d o" --hmp-after "devlink: on, port 6510" "sendkey p" \
	    --run-after "devlink: pairing open" \
	      "$(DEVLINK_TOOL) pair 127.0.0.1:$(DEVLINK_PORT) --name test-pc --yes > $(BUILD)/devlink-pair.out" \
	    --run-after "devlink: pairing code" \
	      "for i in {1..100}; do grep -q '^Code: ' $(BUILD)/devlink-pair.out 2>/dev/null && break; sleep 0.1; done; sed -n 's/^Code: //p' $(BUILD)/devlink-pair.out | tr -d ' ' > $(BUILD)/devlink-code-pc.out; sed -n 's/.*devlink: pairing code \([0-9]*\) from.*/\1/p' \$$BOOT_CHECK_LOG | tail -n 1 > $(BUILD)/devlink-code-hombre.out; cmp -s $(BUILD)/devlink-code-pc.out $(BUILD)/devlink-code-hombre.out" \
	    --hmp-after "devlink: pairing code" "$(WAIT_1S);sendkey y" \
	    --absent "panic:" "devlink: paired with test-pc" \
	    "settings: saved to the boot stick, sequence 2"
	grep -q "Paired." $(BUILD)/devlink-pair.out
	cp $(BUILD)/boot-check-boot-stick.img $(BUILD)/devlink-stick.img
endef
check-devlink: image image-bios image-fault6 $(ballast_DIR)/KERNEL.ELF $(BUILD)/tools/elf2hunk $(TEST_DISK) $(TEST_DISK2) $(ZERO_DISK) $(M68K_HUNKS)
	$(call devlink_pair)
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "devlink: on, port 6510" "$(DEVLINK_TOOL) ping" \
	    --absent "panic:" "devlink: test-pc connected from 10.0.2.2"
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "devlink: on, port 6510" \
	      "$(DEVLINK_TOOL) run $(BUILD)/m68k/version.hunk > $(BUILD)/devlink-run.out" \
	    --absent "panic:" "devlink: wrote RAM:version.hunk" \
	    "m68k: RAM:version.hunk returned 0"
	grep -q "Hombre test version 1" $(BUILD)/devlink-run.out
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "devlink: on, port 6510" \
	      "timeout --preserve-status -s INT 15 $(DEVLINK_TOOL) run C:mousetest > $(BUILD)/devlink-break.out" \
	    --absent "panic:" "m68k: C:mousetest returned 0"
	grep -q "mousetest: break" $(BUILD)/devlink-break.out
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "devlink: on, port 6510" \
	      "$(DEVLINK_TOOL) log > $(BUILD)/devlink-log.out" \
	    --absent "panic:" "devlink: test-pc connected from 10.0.2.2"
	grep -q "devlink: on, port 6510" $(BUILD)/devlink-log.out
	grep -q "Hombre kernel booted" $(BUILD)/devlink-log.out
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "devlink: on, port 6510" \
	      "$(DEVLINK_TOOL) insert $(LHA_CHECK_FIXTURE) > $(BUILD)/devlink-mount.out; $(DEVLINK_TOOL) eject LH0 > $(BUILD)/devlink-unmount.out" \
	    --absent "panic:" "devlink: mount subdir.lzh as LH0" "devlink: unmount LH0"
	grep -q "as LH0:" $(BUILD)/devlink-mount.out
	grep -q "Ejected LH0:" $(BUILD)/devlink-unmount.out
	cp $(BUILD)/hombre-fault6.img $(BUILD)/devlink-fault.img
	mcopy -n -i $(BUILD)/devlink-stick.img@@1048576 ::/HOMBRE.CFG $(BUILD)/devlink-cfg.bin
	mcopy -o -i $(BUILD)/devlink-fault.img@@1048576 $(BUILD)/devlink-cfg.bin ::/HOMBRE.CFG
	rm -f $(BUILD)/devlink-cfg.bin
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-fault.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 --keys "f a u l t spc p f ret" \
	    --run-after "failsafe: F12 opens the monitor" \
	      "$(DEVLINK_TOOL) log > $(BUILD)/devlink-failsafe-log.out && sleep 1 && ($(DEVLINK_TOOL) run $(BUILD)/m68k/version.hunk 2> $(BUILD)/devlink-failsafe-run.out; test \$$? -eq 1) && sleep 1 && $(DEVLINK_TOOL) boot $(KERNEL) > $(BUILD)/devlink-failsafe-boot.out" \
	    --run-after "warm: started by a restart" "$(call devlink_runs,$(KERNEL))" \
	    --after "devlink: starting the received kernel" \
	    "warm: started by a restart" "devlink: on, port 6510"
	grep -q "fault test: pf on cpu" $(BUILD)/devlink-failsafe-log.out
	grep -q "failsafe: the system stopped" $(BUILD)/devlink-failsafe-log.out
	grep -q "only LOG, SHOT, BOOT and REBOOT work" $(BUILD)/devlink-failsafe-run.out
	grep -q "Running the new kernel." $(BUILD)/devlink-failsafe-boot.out
	rm -f $(BUILD)/devlink-fault.img
	$(BOOT_CHECK) --no-disk --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "disk: DF0: waiting for another disk" \
	      "$(DEVLINK_TOOL) run $(BUILD)/m68k/version.hunk > $(BUILD)/devlink-nodisk.out; test \$$? -eq 20" \
	    --absent "panic:" "devlink: on, port 6510" "disk: DF0: waiting for another disk" \
	    "disk: DF0: none, starting for the dev link" "shell: ready" \
	    "devlink: wrote RAM:version.hunk" "exec: cannot load LIBS:hombretest.library" \
	    "m68k: RAM:version.hunk returned 20"
	grep -q "Version: cannot open hombretest.library" $(BUILD)/devlink-nodisk.out
	$(BOOT_CHECK) --no-disk --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --hmp-after "disk: DF0: waiting for another disk" "sendkey f12" \
	    --run-after "monitor: open" \
	      "$(DEVLINK_TOOL) --timeout 3 run $(BUILD)/m68k/version.hunk 2> $(BUILD)/devlink-held.out; test \$$? -eq 1" \
	    --hmp-after "devlink: closed: peer closed" "sendkey f12" \
	    --run-after "monitor: closed" \
	      "$(DEVLINK_TOOL) run $(BUILD)/m68k/version.hunk > /dev/null; test \$$? -eq 20" \
	    --after "monitor: closed" \
	    --absent "panic:" "disk: DF0: none, starting for the dev link" \
	    "m68k: RAM:version.hunk returned 20"
	grep -q "Hombre is not ready: close the monitor." $(BUILD)/devlink-held.out
	$(BOOT_CHECK) --no-disk --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "disk: DF0: waiting for another disk" \
	      "$(DEVLINK_TOOL) insert $(ZERO_DISK) 0 2> $(BUILD)/devlink-notdisk.out; test \$$? -eq 4 && sleep 1 && $(DEVLINK_TOOL) insert $(TEST_DISK) > $(BUILD)/devlink-insert0.out" \
	    --absent "panic:" --absent "starting for the dev link" \
	    "devlink: could not insert in DF0: not a disk image" "devlink: inserted DF0" \
	    "volume: HombreTest (OFS)" "startup: running S:Startup-Sequence" \
	    "m68k: C:Version returned 0"
	grep -q "DF0: not a disk image." $(BUILD)/devlink-notdisk.out
	grep -q "Inserted test-disk.dms in DF0:." $(BUILD)/devlink-insert0.out
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "devlink: on, port 6510" \
	      "for i in {1..300}; do grep -q 'startup: ended' \$$BOOT_CHECK_LOG && break; sleep 0.1; done; $(DEVLINK_TOOL) insert $(TEST_DISK2) DF1: > $(BUILD)/devlink-insert1.out && sleep 1 && $(DEVLINK_TOOL) insert $(TEST_DISK) 1 >> $(BUILD)/devlink-insert1.out && sleep 1 && $(DEVLINK_TOOL) run DF1:C/Version > $(BUILD)/devlink-df1.out && sleep 1 && $(DEVLINK_TOOL) eject df1 >> $(BUILD)/devlink-insert1.out" \
	    --absent "panic:" "devlink: inserted DF1: HombreTwo (write-protected)" \
	    "dos: DF1: disk changed to HombreTwo" "devlink: inserted DF1: HombreTest" \
	    "m68k: DF1:C/Version returned 0" "devlink: ejected DF1" "dos: DF1: disk removed"
	grep -q "Inserted test-disk2.dms in DF1:." $(BUILD)/devlink-insert1.out
	grep -q "Ejected DF1:." $(BUILD)/devlink-insert1.out
	grep -q "Hombre test version 1" $(BUILD)/devlink-df1.out
	$(BOOT_CHECK) --reboot --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "devlink: on, port 6510" \
	      "$(DEVLINK_TOOL) install $(KERNEL) > $(BUILD)/devlink-install.out && sleep 1 && $(DEVLINK_TOOL) reboot --reset >> $(BUILD)/devlink-install.out" \
	    --run-after "devlink: on, port 6510" "$(call devlink_runs,$(KERNEL))" \
	    --absent "panic:" --absent "HOMBRE.KRN invalid" \
	    --after "devlink: saved $(call file_size,$(KERNEL)) bytes to HOMBRE.KRN" \
	    --after "loader: HOMBRE.KRN is $(call file_size,$(KERNEL)) bytes" \
	    "devlink: on, port 6510" "devlink: test-pc connected from 10.0.2.2"
	grep -q "Installed; reboot to start it." $(BUILD)/devlink-install.out
	cp $(BUILD)/boot-check-boot-stick.img $(BUILD)/devlink-slot.img
	$(BOOT_CHECK) --reboot --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-slot.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "devlink: on, port 6510" \
	      "$(DEVLINK_TOOL) install $(BUILD)/tools/elf2hunk 2> $(BUILD)/devlink-refused.out; test \$$? -eq 1 && sleep 1 && $(DEVLINK_TOOL) reboot --reset" \
	    --run-after "devlink: on, port 6510" \
	      "sleep 1; $(DEVLINK_TOOL) save --clear && sleep 1 && $(DEVLINK_TOOL) reboot --reset" \
	    --absent "panic:" --absent "devlink: saving" \
	    --after "devlink: kernel refused: not a kernel ELF" \
	    --after "loader: HOMBRE.KRN is $(call file_size,$(KERNEL)) bytes" \
	    --after "devlink: cleared HOMBRE.KRN" \
	    "loader: HOMBRE.KRN invalid: no header, using KERNEL.ELF" "devlink: on, port 6510"
	grep -q "Hombre refused the kernel: not a kernel ELF." $(BUILD)/devlink-refused.out
	$(BOOT_CHECK) --reboot --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-slot.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "devlink: on, port 6510" "$(DEVLINK_TOOL) install $(KERNEL); true" \
	    --hmp-after "devlink: writing HOMBRE.KRN" "system_reset" \
	    --absent "panic:" --absent "devlink: saved" \
	    --after "devlink: writing HOMBRE.KRN" \
	    "loader: HOMBRE.KRN invalid: no header, using KERNEL.ELF" "devlink: on, port 6510"
	$(call devlink_spoil_slot,$(BUILD)/devlink-slot.img)
	$(BOOT_CHECK) --net --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-slot.img \
	    --absent "panic:" "loader: HOMBRE.KRN invalid: kernel CRC differs, using KERNEL.ELF" \
	    "devlink: on, port 6510"
	cp $(IMAGE_BIOS) $(BUILD)/devlink-bios.img
	mcopy -n -i $(BUILD)/devlink-stick.img@@1048576 ::/HOMBRE.CFG $(BUILD)/devlink-cfg.bin
	mcopy -i $(BUILD)/devlink-bios.img@@1048576 $(BUILD)/devlink-cfg.bin ::/HOMBRE.CFG
	rm -f $(BUILD)/devlink-cfg.bin
	$(BOOT_CHECK) --bios --reboot --timeout 180 --disk $(TEST_DISK) \
	    --boot-usb-file $(BUILD)/devlink-bios.img --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "devlink: on, port 6510" \
	      "$(DEVLINK_TOOL) boot $(ballast_DIR)/KERNEL.ELF > $(BUILD)/devlink-boot.out && sleep 1 && $(DEVLINK_TOOL) reboot" \
	    --run-after "devlink: restarting" \
	      "$(call devlink_runs,$(ballast_DIR)/KERNEL.ELF) && sleep 1 && $(DEVLINK_TOOL) save && sleep 1 && $(DEVLINK_TOOL) reboot --reset" \
	    --run-after "bios: HOMBRE.KRN is $(call file_size,$(ballast_DIR)/KERNEL.ELF) bytes" \
	      "$(call devlink_runs,$(ballast_DIR)/KERNEL.ELF)" \
	    --absent "panic:" --absent "warm: restart failed" --absent "HOMBRE.KRN invalid" \
	    --after "devlink: starting the received kernel" \
	    --after "warm: entering the kernel again" --after "warm: started by a restart" \
	    --after "devlink: restarting" --after "warm: started by a restart" \
	    --after "devlink: saved $(call file_size,$(ballast_DIR)/KERNEL.ELF) bytes to HOMBRE.KRN" \
	    --after "bios: HOMBRE.KRN is $(call file_size,$(ballast_DIR)/KERNEL.ELF) bytes" \
	    "devlink: on, port 6510"
	grep -q "Running the new kernel." $(BUILD)/devlink-boot.out
	$(BOOT_CHECK) --bios --reboot --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-bios.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "devlink: on, port 6510" \
	      "$(DEVLINK_TOOL) install $(KERNEL) && sleep 1 && $(DEVLINK_TOOL) reboot --reset" \
	    --run-after "devlink: on, port 6510" "$(call devlink_runs,$(KERNEL))" \
	    --absent "panic:" --absent "HOMBRE.KRN invalid" \
	    --after "devlink: saved $(call file_size,$(KERNEL)) bytes to HOMBRE.KRN" \
	    --after "bios: HOMBRE.KRN is $(call file_size,$(KERNEL)) bytes" "devlink: on, port 6510"
	cp $(BUILD)/boot-check-boot-stick.img $(BUILD)/devlink-bios.img
	$(call devlink_spoil_slot,$(BUILD)/devlink-bios.img)
	$(BOOT_CHECK) --bios --net --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-bios.img \
	    --absent "panic:" "bios: HOMBRE.KRN invalid: kernel CRC differs, using KERNEL.ELF" \
	    "devlink: on, port 6510"
	rm -f $(BUILD)/devlink-slot.img $(BUILD)/devlink-bios.img

# What starts the system at the sad disk over the link, and what never
# does. A run asked for while the monitor's window is open keeps nothing:
# the PC gives up, the window closes, and the sad disk stays. Pings and log
# reads, however many, leave it too. A run that is waiting when the window
# is closed, or when nothing holds it, starts the system without a disk.
check-devlink-saddisk: image $(TEST_DISK) $(M68K_HUNKS)
	$(call devlink_pair)
	$(BOOT_CHECK) --no-disk --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --hmp-after "disk: DF0: waiting for another disk" "sendkey f12" \
	    --run-after "monitor: open" \
	      "$(DEVLINK_TOOL) --timeout 3 run $(BUILD)/m68k/version.hunk 2> $(BUILD)/devlink-stale.out; test \$$? -eq 1" \
	    --hmp-after "devlink: closed: peer closed" "sendkey f12" \
	    --run-after "monitor: closed" \
	      "sleep 12; $(DEVLINK_TOOL) log > $(BUILD)/devlink-stale-log.out || exit 1; if grep -qE 'starting for the dev link|window opened HombreShell|shell: ready' \$$BOOT_CHECK_LOG; then exit 1; fi; sleep 1; $(DEVLINK_TOOL) run $(BUILD)/m68k/version.hunk > /dev/null; test \$$? -eq 20" \
	    --after "monitor: closed" \
	    --absent "panic:" "disk: DF0: none, starting for the dev link" \
	    "m68k: RAM:version.hunk returned 20"
	grep -q "Hombre is not ready: close the monitor." $(BUILD)/devlink-stale.out
	grep -q "disk: DF0: waiting for another disk" $(BUILD)/devlink-stale-log.out
	$(BOOT_CHECK) --no-disk --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "disk: DF0: waiting for another disk" \
	      "for i in 1 2 3 4 5 6 7 8; do $(DEVLINK_TOOL) ping > /dev/null && sleep 1 && $(DEVLINK_TOOL) log > $(BUILD)/devlink-loop-log.out && sleep 1 || exit 1; done; if grep -qE 'starting for the dev link|shell: ready' \$$BOOT_CHECK_LOG; then exit 1; fi; $(DEVLINK_TOOL) run $(BUILD)/m68k/version.hunk > /dev/null; test \$$? -eq 20" \
	    --absent "panic:" "disk: DF0: waiting for another disk" \
	    "devlink: test-pc asked for dos: the sad disk starts the system" \
	    "disk: DF0: none, starting for the dev link" "m68k: RAM:version.hunk returned 20"
	grep -q "disk: DF0: waiting for another disk" $(BUILD)/devlink-loop-log.out

# The dev link's input as a program sees it: the monitor by key and mouse,
# typed text read back by the shell, joytest's keyboard codes and both game
# ports, the same joysticks for a program that stays on the system, F12
# opening the monitor at the sad disk, and input still working after the
# machine stopped.
check-devlink-input: image image-fault6 $(TEST_DISK) $(M68K_HUNKS)
	$(call devlink_pair)
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "shell: ready" \
	      "$(DEVLINK_TOOL) script -e 'key f12; wait 1; mouse --abs 363 18 left; wait 1; key f12'" \
	    --absent "panic:" "devlink: input from test-pc" \
	    "monitor: open" "monitor: tab settings" "monitor: closed"
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "shell: ready" \
	      "$(DEVLINK_TOOL) type --enter 'echo Link:test/1=(ok)'; sleep 1; $(DEVLINK_TOOL) log > $(BUILD)/devlink-type.out" \
	    --absent "panic:" "Link:test/1=(ok)"
	test $$(grep -c 'Link:test/1=(ok)' $(BUILD)/devlink-type.out) -ge 2
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "shell: ready" "$(DEVLINK_TOOL) type --enter joytest" \
	    --run-after "joytest: ready" \
	      "$(DEVLINK_TOOL) script -e 'joy 2 up+fire; joy 1 left; joy 1 unplug; key a; key +lshift' \
	       && sleep 1 \
	       && (timeout -s INT 2 $(DEVLINK_TOOL) key a:10000; true) \
	       && sleep 1 \
	       && $(DEVLINK_TOOL) key esc" \
	    --absent "panic:" \
	    "joytest: port 2 up" "joytest: port 2 fire" "joytest: port 2 centre" \
	    "joytest: port 1 left" "joytest: key 20 down" "joytest: key 20 up" \
	    "joytest: key 60 down" "joytest: key 60 up" \
	    "devlink: let go of the held input" "joytest: done" \
	    "m68k: C:joytest returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "shell: ready" "$(DEVLINK_TOOL) type --enter 'joytest os'" \
	    --run-after "joytest: ready" \
	      "$(DEVLINK_TOOL) script -e 'joy 2 up:300; key left:300; key space:300' \
	       && sleep 1 && grep -q 'joytest: port 2 fire' \$$BOOT_CHECK_LOG \
	       && $(DEVLINK_TOOL) joy 2 fire2:300" \
	    --absent "panic:" "joytest: port 2 up" "joytest: port 2 left" \
	    "joytest: port 2 centre" "joytest: port 2 fire2" "joytest: done" \
	    "m68k: C:joytest returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "shell: ready" "$(DEVLINK_TOOL) type --enter 'joytest quiet'" \
	    --run-after "joytest: ready" \
	      "sleep 1 && $(DEVLINK_TOOL) script -e 'key left:300; key space:300; joy 2 down:300' \
	       && sleep 1 && if grep -q 'joytest: port 2 fire' \$$BOOT_CHECK_LOG; then exit 1; fi \
	       && $(DEVLINK_TOOL) joy 2 fire2:300" \
	    --absent "panic:" --absent "joytest: port 2 left" \
	    "joytest: port 2 down" "joytest: done"
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "shell: ready" "$(DEVLINK_TOOL) type --enter 'joytest busy'" \
	    --run-after "joytest: ready" "sleep 1 && $(DEVLINK_TOOL) key left:2000" \
	    --absent "panic:" \
	    "joytest: port 2 left" "joytest: done" "m68k: C:joytest returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "shell: ready" "$(DEVLINK_TOOL) type --enter 'joytest gameport'" \
	    --run-after "joytest: ready" \
	      "sleep 1 && $(DEVLINK_TOOL) script -e 'key left:300; joy 2 fire:300; joy 2 fire2:300'" \
	    --absent "panic:" \
	    "joytest: gameport left" "joytest: gameport fire" "joytest: done" \
	    "m68k: C:joytest returned 0"
	$(BOOT_CHECK) --no-disk --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "disk: DF0: waiting for another disk" \
	      "$(DEVLINK_TOOL) key f12" \
	    --absent "panic:" --absent "starting for the dev link" \
	    "devlink: input from test-pc" "monitor: open"
	cp $(BUILD)/hombre-fault6.img $(BUILD)/devlink-fault.img
	mcopy -n -i $(BUILD)/devlink-stick.img@@1048576 ::/HOMBRE.CFG $(BUILD)/devlink-cfg.bin
	mcopy -o -i $(BUILD)/devlink-fault.img@@1048576 $(BUILD)/devlink-cfg.bin ::/HOMBRE.CFG
	rm -f $(BUILD)/devlink-cfg.bin
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-fault.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 --keys "f a u l t spc p f ret" \
	    --run-after "failsafe: F12 opens the monitor" "$(DEVLINK_TOOL) key f12" \
	    "failsafe: the system stopped" "devlink: input from test-pc" "monitor: open"
	rm -f $(BUILD)/devlink-fault.img

# AmigaOS 3.1's lowlevel.library, from the user's own copy, reads the
# joystick in port 2 from the keys, which are typed as well.
ifneq ($(strip $(LOWLEVEL)),)
check-lowlevel: image $(TEST_DISK) $(M68K_HUNKS)
	$(call devlink_pair)
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 \
	    --run-after "shell: ready" \
	      "$(DEVLINK_TOOL) put '$(LOWLEVEL)' RAM:lowlevel.library && sleep 1 && $(DEVLINK_TOOL) type --enter 'joytest lowlevel'" \
	    --run-after "joytest: ready" \
	      "sleep 1 && $(DEVLINK_TOOL) script -e 'key left:500; wait 1; key space:500; wait 1; joy 2 fire2:500'" \
	    --absent "panic:" --absent "joytest: no lowlevel.library" \
	    "joytest: port 2 left" "joytest: port 2 fire" "joytest: done" \
	    "m68k: C:joytest returned 0"
else
check-lowlevel:
	@echo "set LOWLEVEL=<path to lowlevel.library of a Workbench 3.1 disk>" >&2; exit 1
endif

# A shot over the dev link shows what QEMU's own screen holds at the same
# moment: at the sad disk, with the monitor open there, while spritetest
# runs on one and four processors, on a machine a failure stopped, and on
# a laptop's screen. A shot at the sad disk starts nothing: the system
# still waits for a disk afterwards.
DEVLINK_SHOT_STATIC ?= 0
# The sad disk's tear drop moves, a box of 10x15 pixels at most.
DEVLINK_SHOT_SAD ?= 0.0003
DEVLINK_SHOT_MONITOR ?= 0.01
# Two sprites move between the shot and the dump: 0.5 to 1% was measured.
DEVLINK_SHOT_MOVING ?= 0.03
DEVLINK_SHOT_WB ?= 0.005
devlink_snap = $(DEVLINK_TOOL) shot $(BUILD)/devlink-shot-$(1).png > $(BUILD)/devlink-shot-$(1).out 2>&1 && python3 -I tools/qmp_screendump.py $(BUILD)/devlink-shot-$(1).ppm
shot_same = python3 -I tools/shot_compare.py $(BUILD)/devlink-shot-$(1).png $(BUILD)/devlink-shot-$(1).ppm --max-differ $(2) $(3)
check-devlink-shot: image image-fault6 $(TEST_DISK)
	$(call devlink_pair)
	rm -f $(BUILD)/devlink-shot-a.png $(BUILD)/devlink-shot-a.ppm \
	    $(BUILD)/devlink-shot-a.out $(BUILD)/devlink-shot-a-ping.out
	$(BOOT_CHECK) --no-disk --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 --qmp \
	    --run-after "disk: DF0: waiting for another disk" \
	      "$(call devlink_snap,a); sleep 3; $(DEVLINK_TOOL) ping > $(BUILD)/devlink-shot-a-ping.out" \
	    --absent "panic:" --absent "starting for the dev link" --absent "shell: ready" \
	    --after "devlink: test-pc connected from 10.0.2.2" \
	    "devlink: shot 1280x800" "devlink: test-pc connected from 10.0.2.2"
	grep -q "Saved 1280x800" $(BUILD)/devlink-shot-a.out
	grep -q "Hombre: kernel" $(BUILD)/devlink-shot-a-ping.out
	$(call shot_same,a,$(DEVLINK_SHOT_SAD))
	rm -f $(BUILD)/devlink-shot-b.png $(BUILD)/devlink-shot-b.ppm $(BUILD)/devlink-shot-b.out
	$(BOOT_CHECK) --no-disk --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 --qmp \
	    --hmp-after "disk: DF0: waiting for another disk" "sendkey f12" \
	    --run-after "monitor: open" "$(call devlink_snap,b)" \
	    --absent "panic:" --absent "starting for the dev link" --absent "shell: ready" \
	    "monitor: open" "devlink: shot 1280x800"
	$(call shot_same,b,$(DEVLINK_SHOT_MONITOR))
	for cores in 1 4; do \
	    rm -f $(BUILD)/devlink-shot-c$$cores.png $(BUILD)/devlink-shot-c$$cores.ppm \
	        $(BUILD)/devlink-shot-c$$cores.out && \
	    HOMBRE_BUILD=$(BUILD) tools/boot_check.sh --smp $$cores --disk $(TEST_DISK) \
	        --boot-usb-file $(BUILD)/devlink-stick.img \
	        --hostfwd tcp::$(DEVLINK_PORT)-:6510 --qmp \
	        --keys "s p r i t e t e s t ret" \
	        --run-after "display: chip set shown" "sleep 1; $(call devlink_snap,c$$cores)" \
	        --absent "panic:" \
	        "display: chip set shown" "devlink: shot " && \
	    $(call shot_same,c$$cores,$(DEVLINK_SHOT_MOVING),--has FF00FF --has FFFF00) || exit 1; \
	done
	rm -f $(BUILD)/devlink-shot-d.png $(BUILD)/devlink-shot-d.ppm \
	    $(BUILD)/devlink-shot-d.out $(BUILD)/devlink-shot-d-run.out
	cp $(BUILD)/hombre-fault6.img $(BUILD)/devlink-fault.img
	mcopy -n -i $(BUILD)/devlink-stick.img@@1048576 ::/HOMBRE.CFG $(BUILD)/devlink-cfg.bin
	mcopy -o -i $(BUILD)/devlink-fault.img@@1048576 $(BUILD)/devlink-cfg.bin ::/HOMBRE.CFG
	rm -f $(BUILD)/devlink-cfg.bin
# The fault prints panic: before the failsafe stops the machine, so as in
# check-devlink's fault6 boot panic: is not an absent marker here.
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/devlink-fault.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 --qmp \
	    --keys "f a u l t spc p f ret" \
	    --run-after "failsafe: F12 opens the monitor" \
	      "$(call devlink_snap,d) && sleep 1 && ($(DEVLINK_TOOL) run $(BUILD)/m68k/version.hunk 2> $(BUILD)/devlink-shot-d-run.out; test \$$? -eq 1)" \
	    "failsafe: the system stopped" "failsafe: F12 opens the monitor" "devlink: shot "
	grep -q "only LOG, SHOT, BOOT and REBOOT work" $(BUILD)/devlink-shot-d-run.out
	$(call shot_same,d,$(DEVLINK_SHOT_STATIC))
	rm -f $(BUILD)/devlink-fault.img
	rm -f $(BUILD)/devlink-shot-e.png $(BUILD)/devlink-shot-e.ppm $(BUILD)/devlink-shot-e.out
	$(BOOT_CHECK) --res 1440x900 --disk $(TEST_DISK) \
	    --boot-usb-file $(BUILD)/devlink-stick.img \
	    --hostfwd tcp::$(DEVLINK_PORT)-:6510 --qmp \
	    --run-after "startup: ended" "$(call devlink_snap,e)" \
	    --absent "panic:" \
	    "startup: ended" "devlink: shot 1440x900"
	grep -q "Saved 1440x900" $(BUILD)/devlink-shot-e.out
	$(call shot_same,e,$(DEVLINK_SHOT_WB))
	rm -f $(BUILD)/devlink-shot-a.png $(BUILD)/devlink-shot-a.ppm \
	    $(BUILD)/devlink-shot-a.out $(BUILD)/devlink-shot-a-ping.out \
	    $(BUILD)/devlink-shot-b.png $(BUILD)/devlink-shot-b.ppm $(BUILD)/devlink-shot-b.out \
	    $(BUILD)/devlink-shot-c1.png $(BUILD)/devlink-shot-c1.ppm $(BUILD)/devlink-shot-c1.out \
	    $(BUILD)/devlink-shot-c4.png $(BUILD)/devlink-shot-c4.ppm $(BUILD)/devlink-shot-c4.out \
	    $(BUILD)/devlink-shot-d.png $(BUILD)/devlink-shot-d.ppm $(BUILD)/devlink-shot-d.out \
	    $(BUILD)/devlink-shot-d-run.out \
	    $(BUILD)/devlink-shot-e.png $(BUILD)/devlink-shot-e.ppm $(BUILD)/devlink-shot-e.out

# No library function can be bypassed unnoticed, and the register lists of
# the patchable ones match the developer kit's where it is at hand.
check-patching:
	python3 -I tools/check_gates.py
	python3 -I tools/check_fd_regs.py
	python3 -I tests/check_scripts_test.py

# No folders of the sources include each other in a ring.
check-layers:
	python3 -I tools/check_layers.py
	python3 -I tests/check_layers_test.py

# Host tools, built like the tests.

$(ADFTOOL): tools/adftool.cpp $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ)
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) $< $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ) -o $@

$(MKHDF): tools/mkhdf.cpp $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ)
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) $< $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ) -o $@

$(TEST_HDF): $(MKHDF) $(TEST_DISK)
	$(MKHDF) $@ $(TEST_DISK)

$(TEST_HDF4K): $(MKHDF) $(TEST_DISK)
	$(MKHDF) --gpt4k $@ $(TEST_DISK)

# The picture disk boots a shell from a hard disk without a Startup-Sequence
# and leaves Disks the first drawer of the partition, where the monitor's
# fixed key sequence finds it.
$(BROWSE_HDF): $(MKHDF) $(TEST_DISK) $(PIC_DISK)
	$(MKHDF) --add DH0:Disks/test.dms=$(TEST_DISK) $@ $(PIC_DISK)

$(USB_NOTE):
	@mkdir -p $(@D)
	printf 'Floppy images for Hombre\n' > $@

$(USB_STICK): tools/make_usb_stick.sh $(TEST_DISK) $(TEST_DISK2) $(USB_NOTE)
	tools/make_usb_stick.sh $@ fat32 $(TEST_DISK)=test-disk.dms \
	    $(TEST_DISK2)=games/test-disk2.dms $(USB_NOTE)=readme.txt

$(USB_STICK16): tools/make_usb_stick.sh $(TEST_DISK) $(TEST_DISK2) $(USB_NOTE)
	tools/make_usb_stick.sh $@ fat16 $(TEST_DISK)=test-disk.dms \
	    $(TEST_DISK2)=games/test-disk2.dms $(USB_NOTE)=readme.txt

MKDISK    := $(BUILD)/tools/mkdisk

$(MKDISK): tools/mkdisk.cpp $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ)
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) $< $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ) -o $@

MKPICDISK := $(BUILD)/tools/mkpicdisk

$(MKPICDISK): tools/mkpicdisk.cpp tests/image_fixtures.hpp tests/png_writer.hpp \
        tests/png_icon_fixtures.hpp \
        $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ)
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) $< $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) $(LHASA_HOBJ) -o $@

# Compares Hombre's reading of the archives under ARCHIVE_DIR with lsar and
# unar. It is for local checks of real archives and is no part of make test.
ARCHIVE_CHECK := $(BUILD)/tools/archive_check
ARCHIVE_MATCH ?= *.lha
export ARCHIVE_DIR ARCHIVE_MATCH ARCHIVE_SAMPLE ARCHIVE_BYTES

$(ARCHIVE_CHECK): tools/archive_check.cpp $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) \
        $(MONO_HOBJ) $(LHASA_HOBJ)
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) $< $(COMMON_HOBJ) $(IMAGE_HOBJ) $(LWIP_HOBJ) $(MONO_HOBJ) \
	    $(LHASA_HOBJ) -o $@

# The LZX archive the archive boot checks mount, written with the test writer.
$(LZX_FIXTURE_TOOL): tools/lzx_fixture.cpp tests/lzx_writer.hpp
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) $< -o $@

.PHONY: test-archives
test-archives: $(ARCHIVE_CHECK)
	@test -n "$$ARCHIVE_DIR" || { echo "set ARCHIVE_DIR=<folder of archives>" >&2; exit 1; }
	python3 -I tools/archive_compare.py --dir "$$ARCHIVE_DIR" --match "$$ARCHIVE_MATCH" \
	    $(if $(ARCHIVE_SAMPLE),--sample "$$ARCHIVE_SAMPLE") $(if $(ARCHIVE_BYTES),--bytes) \
	    --tool $(ARCHIVE_CHECK)

$(PIC_DISK): $(MKPICDISK)
	$(MKPICDISK) $@

$(MULTIVIEW_DISK): $(MKPICDISK)
	$(MKPICDISK) --large $@

$(IMAGETYPES_DISK): $(MKPICDISK)
	$(MKPICDISK) --image-datatypes $@

# The backdrop boot check's hard disk: the Workbench disk's files and the
# pictures and prefs mkpicdisk writes. ENVARC:Sys/WBPattern.prefs is only
# added when the Workbench disk has none, since a file already there is left
# alone; the check copies the prefs into ENV: either way.
$(BACKDROPS_HDF): $(MKHDF) $(ADFTOOL) $(DISK_STAMP) $(MKPICDISK)
	$(CHECK_DISK) --volume Workbench3.1 DISK $(WB31_DISK) C/Copy C/LoadWB
	@mkdir -p $(BACKDROP_DIR)
	$(MKPICDISK) --backdrops $(BACKDROP_DIR)
	@envarc=; \
	if ! $(ADFTOOL) cat "$$DISK" Prefs/Env-Archive/Sys/WBPattern.prefs >/dev/null 2>&1; then \
	    envarc="--add DH0:Prefs/Env-Archive/Sys/WBPattern.prefs=$(BACKDROP_DIR)/WBPattern.prefs"; \
	fi; \
	$(MKHDF) --add DH0:Pics/Tile.png=$(BACKDROP_DIR)/Tile.png \
	         --add DH0:Pics/Photo.jpg=$(BACKDROP_DIR)/Photo.jpg \
	         --add DH0:Pics/True.ilbm=$(BACKDROP_DIR)/True.ilbm \
	         --add DH0:Pics/WBPattern.prefs=$(BACKDROP_DIR)/WBPattern.prefs \
	         --add DH0:Pics/Pictures.prefs=$(BACKDROP_DIR)/Pictures.prefs \
	         $$envarc $@ "$$DISK"

# The PNG icon boot check's hard disk: the test disk's own files and the
# icons mkpicdisk writes, with the startup tool wbpng.
$(PNGICONS_HDF): $(MKHDF) $(MKPICDISK) $(TEST_DISK) $(BUILD)/m68k/wbtest.hunk
	@mkdir -p $(PNGICONS_DIR)
	$(MKPICDISK) --png-icons $(PNGICONS_DIR)
	$(MKHDF) --add DH0:Disk.info=$(PNGICONS_DIR)/Disk.info \
	         --add DH0:Hello.info=$(PNGICONS_DIR)/Hello.info \
	         --add DH0:WBStartup/wbpng=$(BUILD)/m68k/wbtest.hunk \
	         --add DH0:WBStartup/wbpng.info=$(PNGICONS_DIR)/wbpng.info \
	         $@ $(TEST_DISK)

$(LISTTEST_HDF): $(MKHDF) $(TEST_DISK) $(BUILD)/m68k/listtest.hunk
	$(MKHDF) --add DH0:C/listtest=$(BUILD)/m68k/listtest.hunk $@ $(TEST_DISK)

$(LISTTEST_PICS_HDF): $(MKHDF) $(ADFTOOL) $(DISK_STAMP) $(MKPICDISK) $(BUILD)/m68k/listtest.hunk
	$(CHECK_DISK) DISK $(WB31_DISK) C/Assign C/AddDataTypes Libs/datatypes.library
	@mkdir -p $(BACKDROP_DIR)
	$(MKPICDISK) --backdrops $(BACKDROP_DIR)
	$(MKHDF) --add DH0:C/listtest=$(BUILD)/m68k/listtest.hunk \
	         --add DH0:Pics/Tile.png=$(BACKDROP_DIR)/Tile.png $@ "$$DISK"

# The list view boot check's hard disk: the test disk's own files and a
# Disk.info that opens the volume's window as a list of names.
$(LISTVIEW_HDF): $(MKHDF) $(MKPICDISK) $(TEST_DISK)
	@mkdir -p $(LISTVIEW_DIR)
	$(MKPICDISK) --list-view $(LISTVIEW_DIR)
	$(MKHDF) --add DH0:Disk.info=$(LISTVIEW_DIR)/Disk.info $@ $(TEST_DISK)

# The old monitor prefs files the saved-prefs boot check reads from a hard
# disk before they are written into the boot store. They are made again when
# their contents here change.
$(SAVED_PREFS_MONITOR): Makefile
	@mkdir -p $(@D)
	printf 'theme=os4\n' > $@

$(SAVED_PREFS_VOLUME): Makefile
	@mkdir -p $(@D)
	printf 'volume=70\n' > $@

# The old maximum speed word is kept on purpose: a saved file that still
# holds it has to keep working.
$(SAVED_PREFS_HARDWARE): Makefile
	@mkdir -p $(@D)
	printf 'cpu=68000 chipset=ocs floppy=normal joystick=off max68000=on\n' > $@

$(SAVED_PREFS_HDF): $(MKHDF) $(SAVED_PREFS_MONITOR) $(SAVED_PREFS_VOLUME) \
        $(SAVED_PREFS_HARDWARE)
	$(MKHDF) --empty FFS Work \
	    --add DH0:Prefs/Env-Archive/Sys/monitor.prefs=$(SAVED_PREFS_MONITOR) \
	    --add DH0:Prefs/Env-Archive/Sys/volume.prefs=$(SAVED_PREFS_VOLUME) \
	    --add DH0:Prefs/Env-Archive/Sys/hardware.prefs=$(SAVED_PREFS_HARDWARE) \
	    $@

$(MAX_SPEED_PREFS_HARDWARE): Makefile
	@mkdir -p $(@D)
	printf 'maxspeed=on\n' > $@

$(MAX_SPEED_PREFS_HDF): $(MKHDF) $(MAX_SPEED_PREFS_HARDWARE)
	$(MKHDF) --empty FFS Work \
	    --add DH0:Prefs/Env-Archive/Sys/hardware.prefs=$(MAX_SPEED_PREFS_HARDWARE) \
	    $@

ELF2HUNK := $(BUILD)/tools/elf2hunk

$(ELF2HUNK): tools/elf2hunk.cpp
	@mkdir -p $(@D)
	$(HOSTCXX) $(HOSTCXXFLAGS) $< -o $@

# The 68000 programs of the test disk: tools/m68k/<name>.s is assembled and
# linked with tools/m68k/hunk.ld, keeping the relocations, and elf2hunk
# turns the ELF executable into a hunk file.
M68K_AS       := m68k-linux-gnu-as
M68K_LD       := m68k-linux-gnu-ld
M68K_PROGRAMS := version hombretest mousetest tasktest timertest loadwb wbtest cgxtest \
                 spintest crashtest inputtest mpbusy mpstress manytest copperbars smctest \
                 spritetest cpu020test sockettest screentest ciatest holetest chiptest \
                 blittest beamtest splittest audiotest bcpltest tracktest alerttest fasttest \
                 hightest privtest wbtask directdraw ssptest vblwait pacetest copperirq \
                 loftest speedtest joytest viewtest clocktest cpu040test reactiontest formtest delay ucoptest ucopfull ucopdeep lacedtest dualtest
M68K_HUNKS    := $(M68K_PROGRAMS:%=$(BUILD)/m68k/%.hunk)

define require_tool
@command -v $(1) >/dev/null || { \
    echo "make: $(1) not found: install binutils-m68k-linux-gnu" >&2; exit 1; }
endef

$(BUILD)/m68k/%.o: tools/m68k/%.s
	$(call require_tool,$(M68K_AS))
	@mkdir -p $(@D)
	$(M68K_AS) $(or $(M68K_CPU),-m68000) $< -o $@

$(BUILD)/m68k/cpu020test.o $(BUILD)/m68k/sockettest.o: M68K_CPU := -m68020
$(BUILD)/m68k/cpu040test.o: M68K_CPU := -m68040

$(BUILD)/m68k/%.elf: $(BUILD)/m68k/%.o tools/m68k/hunk.ld
	$(call require_tool,$(M68K_LD))
	$(M68K_LD) -nostdlib -T tools/m68k/hunk.ld --emit-relocs $< -o $@

$(BUILD)/m68k/%.hunk: $(BUILD)/m68k/%.elf $(ELF2HUNK)
	$(ELF2HUNK) $< $@

# The object and ELF files of the chain are kept, not removed after the
# build as intermediates.
.SECONDARY: $(M68K_PROGRAMS:%=$(BUILD)/m68k/%.o) $(M68K_PROGRAMS:%=$(BUILD)/m68k/%.elf)

# The disk the boot check mounts: an OFS volume packed with SIMPLE tracks.
# It is rebuilt whenever a tool or a program on it changes, and the output
# is reproducible.
$(TEST_DISK): $(MKDISK) $(M68K_HUNKS)
	$(MKDISK) $@ $(M68K_HUNKS)

# The same test disk with a Startup-Sequence that waits five seconds in
# C:Delay, for the boot check that types keys while it runs.
$(SLOW_DISK): $(MKDISK) $(M68K_HUNKS)
	$(MKDISK) --slow $@ $(M68K_HUNKS)

$(TEST_DISK2): $(MKDISK)
	$(MKDISK) --second $@

$(ZERO_DISK):
	@mkdir -p $(@D)
	head -c 1000 /dev/zero > $@

# The octal escape is what every sh printf understands. Byte 100 lies inside
# the first track's packed data, and the test disk has no 0xff there;
# test_testdisk checks both.
$(CORRUPT_DISK): $(TEST_DISK)
	cp $< $@
	printf '\377' | dd of=$@ bs=1 seek=100 conv=notrunc

$(NO_TRACK_ZERO_DISK): $(MKDISK)
	$(MKDISK) --no-track-zero $@

# disk-image pads DISK to whole 512-byte sectors in DISK_IMG, and DISK1 to
# DISK3, when set, in $(BUILD)/disk1.img to disk3.img. When DISK is the
# default test disk, that is built first.
ifeq ($(origin DISK),file)
disk-image: $(TEST_DISK)
endif

disk-image:
	tools/make_disk.sh "$$DISK" $(DISK_IMG)
	for n in 1 2 3; do \
	    eval "src=\$${DISK$$n:-}"; \
	    rm -f $(BUILD)/disk$$n.img; \
	    if [ -n "$$src" ]; then tools/make_disk.sh "$$src" $(BUILD)/disk$$n.img || exit 1; fi; \
	done

# Unpacks every DMS archive below DMS_DIR with both xdms and adftool and
# compares the images. The path reaches the script through the environment,
# so spaces and shell characters in it are safe.
ifdef DMS_DIR
test-dms: $(ADFTOOL)
	tools/dms_compare.sh "$$DMS_DIR"
else
test-dms:
	@echo "skipping: set DMS_DIR"
endif

# Runs the 68000 single-step suite (a clone of SingleStepTests/680x0 in
# M68K_TESTS_DIR) through the translator, over the files of 68000/v1 that
# match M68K_FILES. Each is unpacked into M68K_SUITE once. Both variables
# reach the recipe through the environment, so spaces and shell characters
# in them are safe; M68K_FILES is a glob, expanded there.
M68K_SUITE := $(BUILD)/m68k-suite
M68K_FILES ?= *
# M68K_SUITE_ARGS=--cycles compares the cycle table with the vectors' counts.
M68K_SUITE_ARGS ?=
export M68K_TESTS_DIR M68K_FILES

ifdef M68K_TESTS_DIR
test-m68k: $(BUILD)/tests/test_m68k_suite
	@mkdir -p $(M68K_SUITE)
	@set -e; set -- ; \
	for gz in "$$M68K_TESTS_DIR"/68000/v1/$$M68K_FILES.json.gz; do \
	    [ -f "$$gz" ] || { echo "no suite file matches $$gz" >&2; exit 1; }; \
	    json="$(M68K_SUITE)/$$(basename "$$gz" .gz)"; \
	    [ "$$json" -nt "$$gz" ] || { zcat "$$gz" > "$$json.part"; mv "$$json.part" "$$json"; }; \
	    set -- "$$@" "$$json"; \
	done; \
	$< $(M68K_SUITE_ARGS) "$$@"
else
test-m68k:
	@echo "skipping: set M68K_TESTS_DIR"
endif

clean:
	rm -rf $(BUILD)

-include $(LOADER_OBJ:.o=.d)
-include $(KERNEL_OBJ:.o=.d)
-include $(BIOS_OBJ:.o=.d)
-include $(TEST_BIN:%=%.d)
-include $(BUILD)/tests/test_extra_themes.d
-include $(ADFTOOL).d
-include $(MKHDF).d
-include $(MKDISK).d
-include $(MKPICDISK).d
-include $(ELF2HUNK).d
-include $(COMMON_HOBJ:.o=.d)
-include $(IMAGE_KOBJ:.o=.d) $(IMAGE_HOBJ:.o=.d)
-include $(LWIP_KOBJ:.o=.d) $(LWIP_HOBJ:.o=.d)
-include $(MONO_KOBJ:.o=.d) $(MONO_HOBJ:.o=.d)
-include $(LHASA_KOBJ:.o=.d) $(LHASA_HOBJ:.o=.d)

# The wired network on QEMU's user-mode network: an address by DHCP, a
# machine without a card, a warm restart, and a manual address typed into the
# monitor. The snapshot drive is a SATA disk, so the settings of a boot from
# it go to that hard disk; the sticks keep theirs.
NET_MANUAL_KEYS := f12 3 a 1 0 dot 0 dot 2 dot 5 0 tab 2 5 5 dot 2 5 5 dot 2 5 5 dot 0 tab \
                   1 0 dot 0 dot 2 dot 2 tab 1 0 dot 0 dot 2 dot 3 tab ret f12

.PHONY: check-net
check-net: image image-bios $(TEST_DISK)
	$(BOOT_CHECK) --disk $(TEST_DISK) --net --absent "panic:" \
	    "net: wired card virtio-net 52:54:00:12:34:56" "net: wired link up" \
	    "net: wired address 10.0.2.15/24 gateway 10.0.2.2 by DHCP" \
	    "net: wired gateway 10.0.2.2 answers" "net: no wifi card"
	$(BOOT_CHECK) --disk $(TEST_DISK) --absent "panic:" "net: no wired card" \
	    "net: loopback only" "m68k: C:Version returned 0"
	$(BOOT_CHECK) --disk $(TEST_DISK) --net --keys "f12 r y" --after "warm: restart" \
	    --absent "panic:" "net: wired address 10.0.2.15/24 gateway 10.0.2.2 by DHCP"
	$(BOOT_CHECK) --disk $(TEST_DISK) --net --keys "$(NET_MANUAL_KEYS)" --absent "panic:" \
	    "monitor: tab network" "monitor: network wired on manual" \
	    "net: wired address 10.0.2.50/24 gateway 10.0.2.2 manual"
	$(BOOT_CHECK) --disk $(TEST_DISK) --net --absent "panic:" \
	    --absent "settings: kept in memory only" "settings: the boot volume is on hd0" \
	    "settings: none on the boot disk yet"
	$(BOOT_CHECK) --disk $(TEST_DISK) --net --boot-usb --keys "$(NET_MANUAL_KEYS)" \
	    --absent "panic:" "settings: none on the boot stick yet" \
	    "net: wired address 10.0.2.50/24 gateway 10.0.2.2 manual" \
	    "settings: saved to the boot stick, sequence 1"
	cp $(BUILD)/boot-check-boot-stick.img $(BUILD)/net-stick-saved.img
	$(BOOT_CHECK) --disk $(TEST_DISK) --net --boot-usb-file $(BUILD)/net-stick-saved.img \
	    --absent "panic:" "settings: read from the boot stick, sequence 1" \
	    "net: wired address 10.0.2.50/24 gateway 10.0.2.2 manual" \
	    "net: wired gateway 10.0.2.2 answers"
	mdir -i $(BUILD)/net-stick-saved.img@@1048576 ::/HOMBRE.CFG | grep -q 16384
	$(BIOS_CHECK) --disk $(TEST_DISK) --net --boot-usb --keys "$(NET_MANUAL_KEYS)" \
	    --absent "panic:" "settings: saved to the boot stick, sequence 1"
	cp $(BUILD)/boot-check-boot-stick.img $(BUILD)/net-stick-saved-bios.img
	$(BIOS_CHECK) --disk $(TEST_DISK) --net --boot-usb-file $(BUILD)/net-stick-saved-bios.img \
	    --absent "panic:" "settings: read from the boot stick, sequence 1" \
	    "net: wired address 10.0.2.50/24 gateway 10.0.2.2 manual"
	rm -f $(BUILD)/net-stick-saved.img $(BUILD)/net-stick-saved-bios.img
	$(BOOT_CHECK) --disk $(TEST_DISK) --net --boot-usb --keys "f12 3 l f12" --absent "panic:" \
	    --absent "log: saving to the boot stick failed" "log: saved to the boot stick"
	mtype -i $(BUILD)/boot-check-boot-stick.img@@1048576 ::/HOMBRE.LOG | \
	    grep -aq "net: wired card"

# Settings on a hard disk Hombre was installed on, under OVMF and SeaBIOS,
# and on an IDE disk of the pc machine under SeaBIOS, as a laptop whose SATA
# controller runs in IDE mode boots. The loader's installer copies the boot
# stick onto an empty SATA disk that holds a pattern; with the stick still
# in, two volumes carry the boot volume's serial and the settings stay in
# memory. The installed disk then
# boots twice: the first saves the settings, the second reads them back and
# saves the log. Neither the installed partition table nor anything past the
# installed image, the backup GPT's sectors at the end aside, may change.
# SeaBIOS writes to an IDE disk 16 bits at a time, and each write leaves the
# virtual machine: some 10 s a MiB. An install that also copied the free space
# would not end in the time given.
HD_SETTINGS_MIB := 96
HD_IMAGE_BYTES := 67108864
HD_INSTALL_KEYS := --hmp-after "Press I within 3 seconds" "sendkey i" \
    --hmp-after "Choose a disk from 1 to 1" "sendkey 1" \
    --hmp-after "Type YES and press Enter" \
      "sendkey shift-y;sendkey shift-e;sendkey shift-s;sendkey ret"

# $(1) is the boot check, $(2) the name of the disk image, $(3) the bus the
# disk is installed on.
define hd_settings_check
	yes HombreFill | head -c $(HD_SETTINGS_MIB)M > $(BUILD)/$(2).img
	$(1) --no-disk --net --boot-usb --hdf $(BUILD)/$(2).img --hdf-bus $(3) --hdf-bootindex 1 \
	    $(HD_INSTALL_KEYS) --absent "panic:" "Installed. Remove the boot medium" \
	    "settings: kept in memory only: two volumes carry the boot volume's serial"
	cp $(BUILD)/$(2).img $(BUILD)/$(2)-installed.img
	$(1) --disk $(TEST_DISK) --net --boot-hdf $(BUILD)/$(2).img --keys "$(NET_MANUAL_KEYS)" \
	    --absent "panic:" "settings: the boot volume is on hd0" \
	    "settings: none on the boot disk yet" \
	    "net: wired address 10.0.2.50/24 gateway 10.0.2.2 manual" \
	    "settings: saved to the boot disk, sequence 1"
	$(1) --disk $(TEST_DISK) --net --boot-hdf $(BUILD)/$(2).img --keys "f12 3 l f12" \
	    --absent "panic:" --absent "log: saving to the boot disk failed" \
	    "settings: read from the boot disk, sequence 1" \
	    "net: wired address 10.0.2.50/24 gateway 10.0.2.2 manual" "log: saved to the boot disk"
	mdir -i $(BUILD)/$(2).img@@1048576 ::/HOMBRE.CFG | grep -q 16384
	mtype -i $(BUILD)/$(2).img@@1048576 ::/HOMBRE.LOG | grep -aq "net: wired card"
	cmp -n 1048576 $(BUILD)/$(2).img $(BUILD)/$(2)-installed.img
	yes HombreFill | head -c $(HD_SETTINGS_MIB)M | \
	    cmp -i $(HD_IMAGE_BYTES) -n $$(($(HD_SETTINGS_MIB) * 1048576 - $(HD_IMAGE_BYTES) - 33 * 512)) \
	    $(BUILD)/$(2).img -
	rm -f $(BUILD)/$(2).img $(BUILD)/$(2)-installed.img
endef

.PHONY: check-hd-settings
check-hd-settings: image image-bios $(TEST_DISK)
	$(call hd_settings_check,$(BOOT_CHECK),hd-settings,ahci)
	$(call hd_settings_check,$(BIOS_CHECK),hd-settings-bios,ahci)
	$(call hd_settings_check,$(BIOS_CHECK) --machine pc --timeout 300,hd-settings-ide,ide)

# A program sets the battery clock, and the restarted system reads that time
# from the PC's clock.
.PHONY: check-clock
check-clock: image $(TEST_DISK)
	$(BOOT_CHECK) --smp 4 --disk $(TEST_DISK) --keys "c l o c k t e s t ret" \
	    --hmp-after "m68k: C:clocktest returned 0" "$(MONITOR_STEP);sendkey f12;$(WAIT_4S);sendkey r;$(MONITOR_STEP);sendkey y" \
	    --absent "panic:" --after "warm: started by a restart" "clock: 2031-5-17 10:2"

# The monitor's theme, volume and hardware choices read from the old ENVARC:
# files on a hard disk and written into the boot stick, then read from the
# stick without the old files, picked at the sad disk, and read back from the
# stick over the old files. The hardware file holds the old maximum speed
# word, which the picks carry along to whichever processor runs.
.PHONY: check-saved-prefs
check-saved-prefs: image $(TEST_DISK) $(SAVED_PREFS_HDF)
	$(BOOT_CHECK) --boot-usb --no-disk --hdf $(SAVED_PREFS_HDF) \
	    --absent "panic:" \
	    "theme: os4, saved" "sound: volume 70%, saved" \
	    "hardware: 68000, OCS, Normal, Off, maximum speed, saved" \
	    "monitor: saved theme=os4" "monitor: saved volume=70" \
	    "monitor: saved cpu=68000 chipset=ocs floppy=normal joystick=off maxspeed=on" \
	    "settings: saved to the boot stick"
	cp $(BUILD)/boot-check-boot-stick.img $(BUILD)/saved-prefs-stick.img
	$(BOOT_CHECK) --disk $(TEST_DISK) --boot-usb-file $(BUILD)/saved-prefs-stick.img \
	    --absent "panic:" --absent "monitor: saved" \
	    "theme: os4, saved" "sound: volume 70%, saved" \
	    "hardware: 68000, OCS, Normal, Off, maximum speed, saved" \
	    "m68k: processor 68000, as chosen" "m68k: speed maximum"
	$(BOOT_CHECK) --boot-usb-file $(BUILD)/saved-prefs-stick.img --no-disk \
	    --sound $(BUILD)/saved-prefs.wav \
	    --hmp-after "disk: DF0: waiting for another disk" \
	        "$(WAIT_1S);sendkey f12;$(WAIT_1S);sendkey t;sendkey m;sendkey 4;sendkey right" \
	    --absent "panic:" \
	    "monitor: saved theme=elementary" "monitor: saved volume=70 muted" \
	    "monitor: saved cpu=68020 chipset=ocs floppy=normal joystick=off maxspeed=on"
	cp $(BUILD)/boot-check-boot-stick.img $(BUILD)/saved-prefs-picked.img
	$(BOOT_CHECK) --disk $(TEST_DISK) --hdf $(SAVED_PREFS_HDF) \
	    --boot-usb-file $(BUILD)/saved-prefs-picked.img \
	    --absent "panic:" --absent "monitor: saved" \
	    "theme: elementary, saved" "sound: volume 70% muted, saved" \
	    "hardware: 68020, OCS, Normal, Off, maximum speed, saved"
	rm -f $(BUILD)/saved-prefs-stick.img $(BUILD)/saved-prefs-picked.img

# WiFi against the simulated access points of the wifisim kernel: the
# network chosen from the list and its password typed on the Network tab,
# an address by DHCP through QEMU's user-mode network, the network saved,
# and the saved stick joining again with no keys typed. Neither the
# password nor the key derived from it may show on the console, and
# HOMBRE.CFG holds the key and never the password.
WIFI_SIM_PASSWORD_KEYS := sendkey ret;sendkey h;sendkey o;sendkey m;sendkey b;sendkey r;sendkey e; \
                          sendkey spc;sendkey s;sendkey i;sendkey m;sendkey spc;sendkey 2; \
                          sendkey 0;sendkey 2;sendkey 6;sendkey ret;sendkey f12
WIFI_SIM_PSK := ad83087e656a009647541271be8a6680980cf04b92be21a2805da48ce22127f6

.PHONY: check-wifi-sim
check-wifi-sim: $(BUILD)/hombre-wifisim.img $(TEST_DISK)
	$(BOOT_CHECK) --image hombre-wifisim.img --disk $(TEST_DISK) --net --boot-usb \
	    --keys "f12 3 n" \
	    --hmp-after "wifi: scan found 3 networks" "$(subst ; ,;,$(WIFI_SIM_PASSWORD_KEYS))" \
	    --absent "panic:" --absent "hombre sim 2026" --absent "$(WIFI_SIM_PSK)" \
	    'wifi: joining "HombreSim" 02:00:00:00:00:01 channel 6' "wifi: keys in place" \
	    "net: wifi address 10.0.2.15/24 gateway 10.0.2.2 by DHCP" \
	    "net: default route via wifi" "settings: saved to the boot stick, sequence 1"
	cp $(BUILD)/boot-check-boot-stick.img $(BUILD)/wifi-stick-saved.img
	$(BOOT_CHECK) --image hombre-wifisim.img --disk $(TEST_DISK) --net \
	    --boot-usb-file $(BUILD)/wifi-stick-saved.img \
	    --absent "panic:" --absent "hombre sim 2026" --absent "$(WIFI_SIM_PSK)" \
	    "settings: read from the boot stick, sequence 1" "wifi: keys in place"
	mtype -i $(BUILD)/wifi-stick-saved.img@@1048576 ::/HOMBRE.CFG | \
	    grep -aq "wifi.psk=$(WIFI_SIM_PSK)"
	! mtype -i $(BUILD)/wifi-stick-saved.img@@1048576 ::/HOMBRE.CFG | grep -aq "hombre sim"
	mtype -i $(BUILD)/wifi-stick-saved.img@@1048576 ::/HOMBRE.CFG | \
	    grep -aq "wifi.ssid=486f6d62726553696d"
	rm -f $(BUILD)/wifi-stick-saved.img
