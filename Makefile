# SPDX-License-Identifier: GPL-3.0-only
# Host tests, ABI checks and the skeleton kext. Nothing here loads a kext.

BUILD  := build
CXX    := clang++
PYTHON := python3
OS     := 25G241
KDK    ?= $(firstword $(wildcard /Library/Developer/KDKs/KDK_*_$(OS).kdk))
SDK    := $(shell xcrun --sdk macosx --show-sdk-path 2>/dev/null)
KERNEL := $(SDK)/System/Library/Frameworks/Kernel.framework/Headers
WARN   := -Wall -Wextra -Werror -Wshadow
# IO80211Controller itself derives from the deprecated IOEthernetController.
KWARN  := $(WARN) -Wframe-larger-than=1024 -Wno-deprecated-declarations
KFLAGS := -arch x86_64 -mkernel -fno-builtin -nostdinc -DKERNEL -DKERNEL_PRIVATE -isystem $(KERNEL) -O2 -g
KCXX   := -std=gnu++17 -fapple-kext -fno-rtti -fno-exceptions

ABI     := abi/$(OS).json
HEADERS := src/io80211/abi/Family.hpp src/io80211/guard/Allowlist.hpp
CPP     := $(shell find src -name '*.cpp')
# Chip and frame code without kernel dependencies: the host tests build it too.
LOGIC   := $(shell find src/chip src/wlan -name '*.cpp')
HPP     := $(shell find src -name '*.hpp')
OBJ     := $(CPP:src/%.cpp=$(BUILD)/kext/%.o) $(BUILD)/kext/kmod_info.o
KEXT    := $(BUILD)/RyzentoshWireless.kext

.PHONY: all test layout abi-fresh generate kext symbols clean
all: test layout kext symbols

generate:
	$(PYTHON) tools/abi/gen_headers.py $(ABI) abi/returns.json -o src/io80211/abi/Family.hpp
	$(PYTHON) tools/abi/gen_allowlist.py $(ABI) -o src/io80211/guard/Allowlist.hpp

test: $(BUILD)/abi_guard_test $(BUILD)/chip_test $(BUILD)/bringup_test $(BUILD)/awdl_datapath_test \
      $(BUILD)/awdl_channel_sequence_test
	$(BUILD)/abi_guard_test
	$(BUILD)/chip_test
	$(BUILD)/bringup_test
	$(BUILD)/awdl_datapath_test
	$(BUILD)/awdl_channel_sequence_test
	$(PYTHON) -m unittest discover -s tests/abi -p 'test_*.py'

$(BUILD)/abi_guard_test: src/io80211/guard/AbiGuard.cpp tests/host/abi_guard_test.cpp $(HPP)
	@mkdir -p $(dir $@)
	$(CXX) -std=gnu++17 $(WARN) -Wconversion -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	  src/io80211/guard/AbiGuard.cpp tests/host/abi_guard_test.cpp -o $@

# The awdl0 datapath is pure: the kernel side implements its interfaces (ADR-0003).
$(BUILD)/awdl_datapath_test: src/io80211/awdl/AwdlDatapath.cpp tests/host/awdl_datapath_test.cpp $(HPP)
	@mkdir -p $(dir $@)
	$(CXX) -std=gnu++17 $(WARN) -Wconversion -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	  src/io80211/awdl/AwdlDatapath.cpp tests/host/awdl_datapath_test.cpp -o $@

# The channel-sequence contract is pure too: component 5 and the infra link are injected (ADR-0004).
$(BUILD)/awdl_channel_sequence_test: src/io80211/awdl/AwdlChannelSequence.cpp tests/host/awdl_channel_sequence_test.cpp $(HPP)
	@mkdir -p $(dir $@)
	$(CXX) -std=gnu++17 $(WARN) -Wconversion -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	  src/io80211/awdl/AwdlChannelSequence.cpp tests/host/awdl_channel_sequence_test.cpp -o $@

$(BUILD)/chip_test $(BUILD)/bringup_test: $(BUILD)/%: tests/host/%.cpp $(LOGIC) $(HPP)
	@mkdir -p $(dir $@)
	$(CXX) -std=gnu++17 $(WARN) -Wconversion -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
	  $(LOGIC) $< -o $@

# The committed headers match the KDK vtables, slot by slot (needs the SDK only).
layout:
	$(PYTHON) tools/abi/check_layout.py $(ABI) src/io80211/abi/Family.hpp --private abi/sdk_private_slots.json

# The committed table and headers are what the tools produce from the KDK.
abi-fresh:
	@test -n "$(KDK)" || { echo "no KDK for $(OS)"; exit 1; }
	@mkdir -p $(BUILD)
	$(PYTHON) tools/abi/extract.py $(KDK) --build $(OS) -o $(BUILD)/abi.json
	cmp $(BUILD)/abi.json $(ABI)
	$(PYTHON) tools/abi/gen_headers.py $(ABI) abi/returns.json -o $(BUILD)/Family.hpp
	cmp $(BUILD)/Family.hpp src/io80211/abi/Family.hpp
	$(PYTHON) tools/abi/gen_allowlist.py $(ABI) -o $(BUILD)/Allowlist.hpp
	cmp $(BUILD)/Allowlist.hpp src/io80211/guard/Allowlist.hpp

$(BUILD)/kext/%.o: src/%.cpp $(HPP)
	@mkdir -p $(dir $@)
	$(CXX) $(KCXX) $(KFLAGS) $(KWARN) -c $< -o $@

$(BUILD)/kext/%.o: src/%.c
	@mkdir -p $(dir $@)
	clang $(KFLAGS) $(KWARN) -c $< -o $@

kext: $(KEXT)
$(KEXT): $(OBJ) src/Info.plist
	@mkdir -p $@/Contents/MacOS
	$(CXX) -arch x86_64 -Xlinker -kext -nostdlib -lkmodc++ -lkmod -lcc_kext -isysroot $(SDK) $(OBJ) \
	  -o $@/Contents/MacOS/RyzentoshWireless
	cp src/Info.plist $@/Contents/Info.plist
	plutil -lint -s $@/Contents/Info.plist

# Every undefined symbol is exported by a library Info.plist declares (needs the KDK).
symbols: $(KEXT)
	$(PYTHON) tools/abi/check_symbols.py $(KEXT) $(KDK) --private abi/sdk_private_slots.json

clean:
	rm -rf $(BUILD)
