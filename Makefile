TARGET := Pseudoregalia3DS
TITLE_ID := 000400000F5E0D00
DKP ?= ./tools/run-dkp.sh
EMBED_ROMFS ?= 0
OOZ_COMMIT ?= 05038060aa68f9187ae9923b2388ca8db40e58d1
PYCGFX_COMMIT ?= 6c2e0cd53a5f4c3265b9aa9a1f30806f8291116e
HOST_CXX := $(shell command -v g++ 2>/dev/null)

BUILD_DIR := build
DIST_DIR := dist
ROMFS_DIR := $(BUILD_DIR)/romfs
CLEAN_ROMFS_DIR := $(BUILD_DIR)/clean_romfs

ifeq ($(EMBED_ROMFS),1)
ACTIVE_ROMFS_DIR := $(ROMFS_DIR)
ROMFS_DEPS := $(wildcard $(ROMFS_DIR)/zones/*.p3z) $(wildcard $(ROMFS_DIR)/data/*.bin)
else
ACTIVE_ROMFS_DIR := $(CLEAN_ROMFS_DIR)
ROMFS_DEPS := $(CLEAN_ROMFS_DIR)/version.txt
endif

# Changes only when EMBED_ROMFS changes, so switching modes always repacks the CIA/3DSX
ROMFS_MODE_STAMP := $(BUILD_DIR)/romfs_mode.stamp
$(shell mkdir -p $(BUILD_DIR); [ "$$(cat $(ROMFS_MODE_STAMP) 2>/dev/null)" = "$(EMBED_ROMFS)" ] || echo "$(EMBED_ROMFS)" > $(ROMFS_MODE_STAMP))

PYTHON_BUILD := $(if $(wildcard build/venv/bin/python3),build/venv/bin/python3,python3)

LIBCTRU := /opt/devkitpro/libctru
ARCH := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS := -g -Wall -Wextra -O2 -ffunction-sections $(ARCH) -D__3DS__ -I$(LIBCTRU)/include -I$(BUILD_DIR) -Isrc
# Test-only defines, e.g. -DP3_TEST_SD_STALL_MS=5000 (always with a separate BUILD_DIR/DIST_DIR)
TEST_DEFS ?=
CXXFLAGS := $(CFLAGS) -std=gnu++17 -fno-exceptions -fno-rtti -MMD -MP $(TEST_DEFS)
LDFLAGS := -specs=3dsx.specs $(ARCH) -Wl,-Map,$(BUILD_DIR)/$(TARGET).map -L$(LIBCTRU)/lib -lcitro2d -lcitro3d -lctru -lm

CPP_SRCS := $(wildcard src/*.cpp)
CPP_OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(CPP_SRCS))

SHADERS := $(wildcard src/shaders/*.v.pica)
SHBIN_OBJS := $(patsubst src/shaders/%.v.pica,$(BUILD_DIR)/%_shbin.o,$(SHADERS))
SHBIN_HDRS := $(patsubst src/shaders/%.v.pica,$(BUILD_DIR)/%_shbin.h,$(SHADERS))
.PRECIOUS: $(BUILD_DIR)/%.shbin $(BUILD_DIR)/%_shbin.s $(BUILD_DIR)/%_shbin.h

.DEFAULT_GOAL := all
.PHONY: all check-deps extract assets banner-deps banner 3dsx cia verify clean

all: cia

check-deps:
	@$(PYTHON_BUILD) -c "import numpy, PIL; print('Python deps OK (numpy, Pillow)')"
	@command -v gcc >/dev/null && command -v git >/dev/null || (echo "Missing gcc/git" >&2; exit 1)
	@if [ -n "$${VGMSTREAM_CLI:-}" ] && [ -x "$$VGMSTREAM_CLI" ]; then echo "vgmstream-cli OK ($$VGMSTREAM_CLI)"; \
	elif [ -x tools/bin/vgmstream-cli ]; then echo "vgmstream-cli OK (tools/bin/vgmstream-cli)"; \
	elif command -v vgmstream-cli >/dev/null 2>&1; then echo "vgmstream-cli OK (PATH)"; \
	else echo "Missing vgmstream-cli (place in tools/bin/, add to PATH, or set VGMSTREAM_CLI)" >&2; exit 1; fi
	@$(DKP) bash -c "command -v arm-none-eabi-g++ >/dev/null && command -v picasso >/dev/null && command -v 3dsxtool >/dev/null && command -v bannertool >/dev/null"
	@$(DKP) bash -c "if ! command -v makerom >/dev/null 2>&1 || ! command -v ctrtool >/dev/null 2>&1; then echo 'Warning: makerom/ctrtool not found (3dsx builds still work; cia/verify require Project_CTR)'; fi"
	@echo "All required dependencies OK."

extract:
	@if [ ! -f tools/bin/libooz.so ]; then \
		mkdir -p build/third_party tools/bin; \
		if [ ! -d build/third_party/ooz ]; then \
			git clone https://github.com/powzix/ooz.git build/third_party/ooz; \
		fi; \
		git -C build/third_party/ooz checkout --quiet $(OOZ_COMMIT); \
		cp tools/ooz_compat/stdafx.h build/third_party/ooz/stdafx.h; \
		$(DKP) g++ -shared -fPIC -O3 -march=x86-64 -mtune=generic -fno-strict-aliasing -fno-tree-vectorize -Wno-write-strings -Wno-unused-result -Ibuild/third_party/ooz tools/ooz_wrapper.cpp build/third_party/ooz/bitknit.cpp build/third_party/ooz/lzna.cpp -o tools/bin/libooz.so; \
	fi
	python3 tools/pak_extract.py $(if $(PAK),--pak "$(PAK)")
	python3 tools/audit_assets.py

tools/bin/dspadpcm_enc: tools/dspadpcm_enc.c
	@mkdir -p tools/bin
	gcc -O3 -Wall -Wextra $< -lm -o $@

tools/bin/t3x_enc: tools/t3x_enc.cpp
	@mkdir -p tools/bin
	@if [ -n "$(HOST_CXX)" ]; then \
		$(HOST_CXX) -O3 -std=c++17 -Wall -Wextra $< -o $@; \
	else \
		$(DKP) g++ -O3 -std=c++17 -Wall -Wextra $< -o $@; \
	fi

banner-deps:
	@mkdir -p build/third_party
	@if [ ! -d build/third_party/pycgfx ]; then \
		git clone https://github.com/skyfloogle/pycgfx.git build/third_party/pycgfx; \
	fi
	@if [ "$(PYCGFX_COMMIT)" != "HEAD" ]; then \
		git -C build/third_party/pycgfx checkout --quiet $(PYCGFX_COMMIT); \
	fi

banner: banner-deps
	$(PYTHON_BUILD) tools/make_3d_banner.py

build/icon.bin build/banner.bin: tools/make_3d_banner.py
	$(PYTHON_BUILD) tools/make_3d_banner.py

$(CLEAN_ROMFS_DIR)/version.txt: assets/romfs_placeholder/version.txt
	@rm -rf $(CLEAN_ROMFS_DIR)
	@mkdir -p $(CLEAN_ROMFS_DIR)
	cp $< $@

assets: tools/bin/dspadpcm_enc tools/bin/t3x_enc
	@mkdir -p $(ROMFS_DIR)
	cp assets/romfs_placeholder/version.txt $(ROMFS_DIR)/version.txt
	python3 tools/convert_textures.py --all-zones
	python3 tools/convert_props.py
	python3 tools/convert_zone.py --all
	python3 tools/convert_maps.py
	python3 tools/convert_skel.py
	python3 tools/convert_ui.py
	python3 tools/convert_notes.py
	python3 tools/convert_audio.py --all
	python3 tools/asset_manifest.py $(ROMFS_DIR)

$(BUILD_DIR)/%.shbin: src/shaders/%.v.pica
	@mkdir -p $(BUILD_DIR)
	$(DKP) picasso -o $@ $<

$(BUILD_DIR)/%_shbin.s $(BUILD_DIR)/%_shbin.h: $(BUILD_DIR)/%.shbin
	$(DKP) bash -c "bin2s -H $(BUILD_DIR)/$*_shbin.h $< > $(BUILD_DIR)/$*_shbin.s"

$(BUILD_DIR)/%_shbin.o: $(BUILD_DIR)/%_shbin.s
	$(DKP) arm-none-eabi-gcc -x assembler-with-cpp $(ARCH) -c $< -o $@

$(BUILD_DIR)/%.o: src/%.cpp $(SHBIN_HDRS)
	@mkdir -p $(BUILD_DIR)
	$(DKP) arm-none-eabi-g++ $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/$(TARGET).elf: $(CPP_OBJS) $(SHBIN_OBJS)
	$(DKP) arm-none-eabi-g++ $^ $(LDFLAGS) -o $@

$(BUILD_DIR)/$(TARGET)_stripped.elf: $(BUILD_DIR)/$(TARGET).elf
	$(DKP) arm-none-eabi-strip -o $@ $<

$(BUILD_DIR)/$(TARGET).3dsx: $(BUILD_DIR)/$(TARGET).elf build/icon.bin $(ROMFS_DEPS) $(ROMFS_MODE_STAMP)
	$(DKP) 3dsxtool $< $@ --smdh=build/icon.bin --romfs=$(ACTIVE_ROMFS_DIR)

$(DIST_DIR)/$(TARGET).cia: $(BUILD_DIR)/$(TARGET)_stripped.elf meta/pseudoregalia.rsf build/icon.bin build/banner.bin $(ROMFS_DEPS) $(ROMFS_MODE_STAMP)
	@mkdir -p $(DIST_DIR)
	$(DKP) makerom -f cia -o $@ -rsf meta/pseudoregalia.rsf -elf $< -icon build/icon.bin -banner build/banner.bin -DROMFS_ROOT=$(ACTIVE_ROMFS_DIR)

3dsx: $(BUILD_DIR)/$(TARGET).3dsx

cia: $(DIST_DIR)/$(TARGET).cia $(BUILD_DIR)/$(TARGET).3dsx

verify: $(DIST_DIR)/$(TARGET).cia
	$(DKP) ctrtool --verify $<
	$(DKP) ctrtool -t cia $<

clean:
	rm -rf $(BUILD_DIR)/*.o $(BUILD_DIR)/*.d $(BUILD_DIR)/*.shbin $(BUILD_DIR)/*_shbin.* $(BUILD_DIR)/$(TARGET).* $(BUILD_DIR)/$(TARGET)_stripped.elf $(CLEAN_ROMFS_DIR) $(DIST_DIR)/$(TARGET).cia

-include $(CPP_OBJS:.o=.d)
