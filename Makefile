# ============================================================
#  SPLB20 libretro core
#  make        -> 32-битная сборка (по умолчанию)
#  make 64     -> 64-битная сборка
#  make all    -> все
#  make clean  -> удалить build32, build64 и build_arm64
# ============================================================

CFLAGS    := -O2 -std=c11 -fPIC -I.
CXXFLAGS  := -O2 -std=c++11 -fPIC -I.
LDFLAGS  := -shared -static-libgcc -static-libstdc++

SOURCES := libretro_core.cpp SPLB20Core.cpp face_render.c brick_config.c
HEADERS := SPLB20Core.h libretro.h face_render.h brick_config.h \
           nanosvg.h nanosvgrast.h stb_image.h

.PHONY: all 32 64 arm64 clean


all: 32 64 arm64

# ---------- 32 бита (по умолчанию) ----------
BUILD32 := build32
T32     := $(BUILD32)/splb20_libretro.dll
O32     := $(patsubst %.c,%.o,$(patsubst %.cpp,%.o,$(SOURCES:%=$(BUILD32)/%)))

32: $(T32)

$(T32): $(O32)
	$(CXX) -shared -o $@ $(O32) $(LDFLAGS)

$(BUILD32)/%.o: %.c $(HEADERS) | $(BUILD32)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD32)/%.o: %.cpp $(HEADERS) | $(BUILD32)
	$(CXX) $(CXXFLAGS) -c -o $@ $<

$(BUILD32):
	mkdir -p $(BUILD32)

# ---------- 64 бита ----------
BUILD64 := build64
T64     := $(BUILD64)/splb20_libretro.dll
O64     := $(patsubst %.c,%.o,$(patsubst %.cpp,%.o,$(SOURCES:%=$(BUILD64)/%)))

64: $(T64)

$(T64): $(O64)
	$(CXX) -shared -o $@ $(O64) $(LDFLAGS)

$(BUILD64)/%.o: %.c $(HEADERS) | $(BUILD64)
	$(CC) $(CFLAGS) -m64 -c -o $@ $<

$(BUILD64)/%.o: %.cpp $(HEADERS) | $(BUILD64)
	$(CXX) $(CXXFLAGS) -m64 -c -o $@ $<

$(BUILD64):
	mkdir -p $(BUILD64)

# ---------- ANDROID 64 бита ----------
NDK ?= $(ANDROID_NDK)
# Пример: NDK := C:/Users/имя/AppData/Local/Android/Sdk/ndk/26.1.10909125
API  ?= 28
GCC64 := $(NDK)/toolchains/llvm/prebuilt/windows-x86_64/bin/aarch64-linux-android$(API)-clang++

arm64: $(SOURCES) $(HEADERS)
	mkdir -p build_arm64
	$(GCC64) -O2 -std=c++11 -shared -fPIC -static-libstdc++ -I. \
		-o brick_emu_libretro_arm64.so \
		$(SOURCES) \
		-llog -lm
	@echo Готово: brick_emu_libretro_arm64.so

clean:
	rm -rf $(BUILD32) $(BUILD64) build_arm64
