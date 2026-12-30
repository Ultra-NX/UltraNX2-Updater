# SPDX-License-Identifier: GPL-2.0-only
# UltraNX2 Updater: a homebrew app that installs UltraNX2 and reloads kaiHEN without a
# restart of the console.
#   make REPOSITORY=OWNER/REPOSITORY   updates from another repository's releases
DEVKITPRO ?= /opt/devkitpro
LIBOUNCE ?= $(DEVKITPRO)/libounce
PORTLIBS ?= $(DEVKITPRO)/portlibs/switch
REPOSITORY ?= Ultra-NX/UltraNX2
VERSION ?= 1.3.0
include $(LIBOUNCE)/switch2_cpu.mk
PREFIX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
OUT := build
OBJECTS := $(patsubst source/%.c,$(OUT)/%.o,$(wildcard source/*.c))
ARCH := $(SWITCH2_CPU) -mtp=soft -fPIE
CFLAGS := $(ARCH) -std=gnu11 -O2 -Wall -Wextra -Werror -ffunction-sections \
    -fdata-sections -MMD -MP -D__SWITCH__ -D__SWITCH2__ \
    -DREPOSITORY='"$(REPOSITORY)"' \
    -Ithird_party/libkaihen -I$(LIBOUNCE)/include -isystem $(PORTLIBS)/include
LDFLAGS := $(ARCH) -specs=$(OUT)/switch.specs -Wl,--gc-sections
LIBS := -L$(LIBOUNCE)/lib -L$(PORTLIBS)/lib -ljson-c -lminizip -lz -lounce_core -lm

all: ultranx2-updater.nro

ultranx2-updater.nro: $(OUT)/ultranx2-updater.nro
	cp $< $@

$(OUT):
	mkdir -p $@

$(OUT)/switch.specs: $(LIBOUNCE)/switch.specs | $(OUT)
	sed 's|%:getenv(DEVKITPRO /libnx/switch.ld)|$(abspath $(LIBOUNCE))/switch.ld|' $< > $@

# Changes only when REPOSITORY does.
$(OUT)/repository: FORCE | $(OUT)
	test "$$(sed -n '1p' $@ 2>/dev/null)" = '$(REPOSITORY)' || echo '$(REPOSITORY)' > $@

$(OUT)/update.o: $(OUT)/repository

$(OUT)/%.o: source/%.c | $(OUT)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

$(OUT)/ultranx2-updater.elf: $(OBJECTS) $(OUT)/switch.specs
	$(PREFIX)gcc $(LDFLAGS) $(OBJECTS) $(LIBS) -o $@

$(OUT)/ultranx2-updater.nacp: Makefile | $(OUT)
	$(DEVKITPRO)/tools/bin/nacptool --create "UltraNX2 Updater" "Ultra-NX" "$(VERSION)" $@

$(OUT)/ultranx2-updater.nro: $(OUT)/ultranx2-updater.elf $(OUT)/ultranx2-updater.nacp icon.jpg
	$(DEVKITPRO)/tools/bin/elf2nro $< $@ --nacp=$(OUT)/ultranx2-updater.nacp --icon=icon.jpg

clean:
	rm -rf $(OUT)
	rm -f ultranx2-updater.nro

FORCE:

-include $(OBJECTS:.o=.d)
.PHONY: all clean FORCE
