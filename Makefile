# Build with MinGW-w64 (cross-compiling from Linux/macOS, or MSYS2 on Windows).
#   make            -> build/TabPowerShortcuts.exe and build/hooktest.exe
#   make test       -> run the portable unit tests with the host compiler
# For Visual Studio, use build.bat instead.

MINGW_PREFIX ?= x86_64-w64-mingw32-
WINCC   := $(MINGW_PREFIX)gcc
WINDRES := $(MINGW_PREFIX)windres
HOSTCC  ?= cc
# Patch number of the version (CI passes the number of commits on main)
VERSION_PATCH ?=
VERDEF := $(if $(VERSION_PATCH),-DTPS_VER_PATCH=$(VERSION_PATCH))

BUILD := build
APP   := $(BUILD)/TabPowerShortcuts.exe
HOOKTEST := $(BUILD)/hooktest.exe
CORETEST_WIN := $(BUILD)/test_core.exe
CORETEST := $(BUILD)/test_core

WINFLAGS := -std=c11 -O2 -Wall -Wextra -Wno-missing-field-initializers \
            -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWIN32_LEAN_AND_MEAN
WINLIBS  := -luser32 -lshell32 -ladvapi32 -lpowrprof -lgdi32 -lwtsapi32 -lole32 -lcfgmgr32
# -static: no MinGW runtime DLLs needed on the target PC
WINLDFLAGS := -static -s

APP_SRC := src/main.c src/settings.c src/hook.c src/power.c src/core.c src/bluetooth.c src/batteryicon.c src/icons.c
HEADERS := src/app.h src/core.h src/icons.h src/version.h res/resource.h

.PHONY: all test clean icons

all: $(APP) $(HOOKTEST) $(CORETEST_WIN)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/app.res.o: res/app.rc res/app.manifest res/app.ico res/paused.ico res/resource.h src/version.h | $(BUILD)
	$(WINDRES) -O coff -I src $(VERDEF) -i res/app.rc -o $@

$(APP): $(APP_SRC) $(HEADERS) $(BUILD)/app.res.o
	$(WINCC) $(WINFLAGS) $(VERDEF) -municode -mwindows -o $@ $(APP_SRC) $(BUILD)/app.res.o $(WINLDFLAGS) $(WINLIBS)

$(HOOKTEST): tests/hooktest.c src/hook.c src/core.c $(HEADERS) | $(BUILD)
	$(WINCC) $(WINFLAGS) -mconsole -o $@ tests/hooktest.c src/hook.c src/core.c $(WINLDFLAGS) -luser32

$(CORETEST_WIN): tests/test_core.c src/core.c src/core.h src/icons.c src/icons.h | $(BUILD)
	$(WINCC) -std=c11 -O2 -Wall -Wextra -o $@ tests/test_core.c src/core.c src/icons.c -static -s

$(CORETEST): tests/test_core.c src/core.c src/core.h src/icons.c src/icons.h | $(BUILD)
	$(HOSTCC) -std=c99 -O1 -g -Wall -Wextra -Wpedantic -o $@ tests/test_core.c src/core.c src/icons.c -lm

test: $(CORETEST)
	./$(CORETEST)

icons:
	python3 tools/make_icons.py

clean:
	rm -rf $(BUILD)
