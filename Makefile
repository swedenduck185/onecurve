# OneCurve
#   make              build the command-line tool (build/onecurve)
#   make module       build the Linux kernel module (linux/onecurve.ko)
#   make test         importer + soft-float checks (no Windows driver needed)
#   make test-driver  also run the real rawaccel.sys against OneCurve (RAWACCEL_SYS=/path/to/rawaccel.sys)
#   make windows      cross-compile build/onecurve.exe (needs x86_64-w64-mingw32-g++)
#   make install      install the tool (PREFIX=/usr/local)

CC      ?= cc
CXX     ?= c++
PREFIX  ?= /usr/local
BUILD   := build
MINGW   ?= x86_64-w64-mingw32-

CFLAGS_CORE := -O2 -ffp-contract=off -Icore
CFLAGS_DRV  := -O2 -Icli/drivers -Ithird_party/yeetmouse -Ithird_party/yeetmouse/driver -Ithird_party/maccel \
               -Ithird_party/yeetmouse/shim -Wno-unused-function
CXXFLAGS_CLI := -O2 -std=c++20 -ffp-contract=off -Wno-changes-meaning -Icore -Icli -Ithird_party/rawaccel-common

CORE_SRC := core/oc_core.c core/oc_soft.c
DRV_SRC  := cli/drivers/yeetmouse_eval.c cli/drivers/maccel_eval.c
CLI_DEPS := $(wildcard cli/*.hpp cli/import/*.hpp cli/drivers/*.h core/*.h)

.PHONY: all module test test-driver windows install clean

all: $(BUILD)/onecurve

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: core/%.c core/*.h | $(BUILD)
	$(CC) $(CFLAGS_CORE) -c $< -o $@

$(BUILD)/ym_eval.o: cli/drivers/yeetmouse_eval.c cli/drivers/driver_eval.h | $(BUILD)
	$(CC) $(CFLAGS_DRV) -c $< -o $@

$(BUILD)/mc_eval.o: cli/drivers/maccel_eval.c cli/drivers/driver_eval.h | $(BUILD)
	$(CC) $(CFLAGS_DRV) -c $< -o $@

OBJS := $(BUILD)/oc_core.o $(BUILD)/oc_soft.o $(BUILD)/ym_eval.o $(BUILD)/mc_eval.o

$(BUILD)/onecurve: cli/main.cpp $(CLI_DEPS) $(OBJS)
	$(CXX) $(CXXFLAGS_CLI) cli/main.cpp $(OBJS) -o $@

$(BUILD)/import_check: tests/import_check.cpp $(CLI_DEPS) $(OBJS)
	$(CXX) $(CXXFLAGS_CLI) tests/import_check.cpp $(OBJS) -o $@

$(BUILD)/soft_fuzz: tests/soft_fuzz.c core/oc_soft.c core/*.h | $(BUILD)
	$(CC) -O2 -Icore tests/soft_fuzz.c core/oc_soft.c -o $@

$(BUILD)/harness: tests/rawaccel_sys_harness.cpp $(BUILD)/oc_core.o $(BUILD)/oc_soft.o
	$(CXX) -O2 -std=c++20 -fshort-wchar -ffp-contract=off -Wno-changes-meaning -Wno-invalid-offsetof \
	    -Icore -Ithird_party/rawaccel-common $< $(BUILD)/oc_core.o $(BUILD)/oc_soft.o -o $@

module:
	$(MAKE) -C linux

test: $(BUILD)/onecurve $(BUILD)/import_check $(BUILD)/soft_fuzz
	$(BUILD)/soft_fuzz 2000000
	$(BUILD)/import_check 60
	tests/fixtures/check.sh $(BUILD)/onecurve

test-driver: test $(BUILD)/harness
	@test -n "$(RAWACCEL_SYS)" || { echo "set RAWACCEL_SYS=/path/to/rawaccel.sys (Raw Accel 1.7.1)"; exit 2; }
	tests/run-all.sh "$(RAWACCEL_SYS)"

windows: | $(BUILD)
	$(MINGW)gcc $(CFLAGS_CORE) -c core/oc_core.c -o $(BUILD)/w_core.o
	$(MINGW)gcc $(CFLAGS_CORE) -c core/oc_soft.c -o $(BUILD)/w_soft.o
	$(MINGW)gcc $(CFLAGS_DRV) -c cli/drivers/yeetmouse_eval.c -o $(BUILD)/w_ym.o
	$(MINGW)gcc $(CFLAGS_DRV) -c cli/drivers/maccel_eval.c -o $(BUILD)/w_mc.o
	$(MINGW)g++ $(CXXFLAGS_CLI) -D_USE_MATH_DEFINES -D__USE_MINGW_ANSI_STDIO=1 -Icli/win-shim cli/main.cpp \
	    $(BUILD)/w_core.o $(BUILD)/w_soft.o $(BUILD)/w_ym.o $(BUILD)/w_mc.o -o $(BUILD)/onecurve.exe \
	    -static -s -lole32 -lshell32 -luuid
	$(MINGW)g++ $(CXXFLAGS_CLI) -D_USE_MATH_DEFINES -D__USE_MINGW_ANSI_STDIO=1 -Icli/win-shim -mwindows cli/main.cpp \
	    $(BUILD)/w_core.o $(BUILD)/w_soft.o $(BUILD)/w_ym.o $(BUILD)/w_mc.o -o $(BUILD)/onecurve-silent.exe \
	    -static -s -lole32 -lshell32 -luuid

install: $(BUILD)/onecurve
	install -Dm755 $(BUILD)/onecurve $(DESTDIR)$(PREFIX)/bin/onecurve
	install -Dm644 -t $(DESTDIR)$(PREFIX)/share/onecurve editor/onecurve-editor.html
	install -Dm644 -t $(DESTDIR)$(PREFIX)/share/onecurve/profiles profiles/*.ocp

clean:
	rm -rf $(BUILD)
	$(MAKE) -C linux clean 2>/dev/null || true
