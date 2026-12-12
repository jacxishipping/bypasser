CC       = cc
CFLAGS   = -Wall -Wextra -std=c99 -D_GNU_SOURCE -O2
LDFLAGS  =

# ------------------------------------------------------------------ #
# Native Windows (MinGW-w64) support.                                 #
#                                                                    #
# On Windows the POSIX headers the sources include (sys/socket.h,    #
# netinet/in.h, arpa/inet.h, ...) do not exist, so the stub headers  #
# in include/compat/win32 are put on the search path and            #
# include/compat/win32_compat.h is force-included to map the POSIX   #
# names onto WinSock and the CRT.  Linking needs ws2_32.             #
# ------------------------------------------------------------------ #
ifeq ($(OS),Windows_NT)
    WINDRES  = windres
    WINRES   = res/tr4mpass.res
    EXTRA_OBJS = $(WINRES)
    CFLAGS  += -Iinclude/compat/win32 -include compat/win32_compat.h
    LDFLAGS += -lws2_32
endif

# Library discovery via pkg-config (warn but do not fail if missing)
PKG_LIBS = libimobiledevice-1.0 libirecovery-1.0 libusb-1.0 \
           libplist-2.0 openssl libcurl libssh2

CFLAGS  += $(shell pkg-config --cflags $(PKG_LIBS) 2>/dev/null)
LDFLAGS += $(shell pkg-config --libs   $(PKG_LIBS) 2>/dev/null)

$(foreach lib,$(PKG_LIBS),$(if $(shell pkg-config --exists $(lib) 2>/dev/null && echo ok),,$(warning Library $(lib) not found by pkg-config)))

# ------------------------------------------------------------------ #
# Feature probes for optional library symbols.                       #
#                                                                    #
# libplist 2.3 added plist_mem_free() and a 4-arg plist_from_memory. #
# Older libirecovery lacked IRECV_SEND_OPT_DFU_NOTIFY_FINISH.        #
# We probe by compiling a canary; on success we emit -D flags so the #
# include/compat/*.h shims pick the right branch. Results are also   #
# written to .build-flags for `tr4mpass doctor` (task 005) to        #
# surface at runtime.                                                #
# ------------------------------------------------------------------ #

PROBE_CFLAGS := $(shell pkg-config --cflags libplist-2.0 libirecovery-1.0 2>/dev/null)

# `#` is a make comment even inside $(shell ...), so emit the `#include`
# via printf's octal escape (\043).
HAVE_PLIST_MEM_FREE  := $(shell printf '\043include <plist/plist.h>\nint main(void){plist_mem_free((void*)0);return 0;}\n' | $(CC) $(PROBE_CFLAGS) -x c -c - -o /dev/null 2>/dev/null && echo 1 || echo 0)
HAVE_PLIST_FROM_MEM4 := $(shell printf '\043include <plist/plist.h>\nint main(void){plist_t p=0; plist_from_memory("",0,&p,(plist_format_t*)0);return 0;}\n' | $(CC) $(PROBE_CFLAGS) -x c -c - -o /dev/null 2>/dev/null && echo 1 || echo 0)
HAVE_IRECV_NOTIFY    := $(shell printf '\043include <libirecovery.h>\nint main(void){return (int)IRECV_SEND_OPT_DFU_NOTIFY_FINISH;}\n' | $(CC) $(PROBE_CFLAGS) -x c -c - -o /dev/null 2>/dev/null && echo 1 || echo 0)

ifeq ($(HAVE_PLIST_MEM_FREE),1)
    CFLAGS += -DTP_PLIST_HAS_MEM_FREE=1
endif
ifeq ($(HAVE_PLIST_FROM_MEM4),1)
    CFLAGS += -DTP_PLIST_HAS_FMT_ARG=1
endif
ifeq ($(HAVE_IRECV_NOTIFY),1)
    CFLAGS += -DTP_IRECV_HAS_NOTIFY_FINISH=1
endif

# Auto-discover all C sources under src/
SRCS     = $(shell find src -name '*.c')
OBJS     = $(SRCS:.c=.o)
TARGET   = tr4mpass

all: .build-flags $(TARGET)

$(TARGET): .chip-db-canary $(OBJS) $(EXTRA_OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(EXTRA_OBJS) $(LDFLAGS)

# Windows version resource + application manifest (see res/tr4mpass.rc).
$(WINRES): res/tr4mpass.rc res/tr4mpass.manifest include/tr4mpass.h
	$(WINDRES) -Iinclude -Ires -O coff -o $@ res/tr4mpass.rc

%.o: %.c
	$(CC) $(CFLAGS) -Iinclude -c -o $@ $<

# .build-flags is a diagnostic file consumed by `tr4mpass doctor`.
# It records which optional symbols the probes detected on this host.
.build-flags:
	@printf 'HAVE_PLIST_MEM_FREE=%s\n'      '$(HAVE_PLIST_MEM_FREE)'  >  $@
	@printf 'HAVE_PLIST_FROM_MEM4=%s\n'     '$(HAVE_PLIST_FROM_MEM4)' >> $@
	@printf 'HAVE_IRECV_NOTIFY_FINISH=%s\n' '$(HAVE_IRECV_NOTIFY)'    >> $@

clean:
	find src -name '*.o' -delete
	rm -f $(TARGET) $(TEST_TARGET) $(MOCK_TARGET) .build-flags $(CHIP_DB_CANARY_BIN) $(WINRES) \
	      $(GUI_EXE) $(GUI_RES)
	find tests -name '*.o' -delete 2>/dev/null || true

# ------------------------------------------------------------------ #
# Chip DB integrity canary (T5, issue #53).                          #
#                                                                    #
# Rebuilt and re-run on every $(TARGET) build. If any well-known     #
# row in include/device/chip_db_table*.h diverges from tests/        #
# chip_db_canary.c's expected (name, marketing, checkm8) tuple, the  #
# probe exits non-zero and the whole build fails -- guarding against #
# a repeat of the 0x8947/0x8960 mislabel bug where the CLI announced #
# the wrong device family. Bypass with STRICT_CHIP_DB=0 only when a  #
# distro-packaged chip table has legitimately diverged.              #
# ------------------------------------------------------------------ #
STRICT_CHIP_DB    ?= 1
CHIP_DB_CANARY_BIN = tests/chip_db_canary.bin

.chip-db-canary: tests/chip_db_canary.c include/device/chip_db_table.h \
                 include/device/chip_db_table_rop.h include/device/chip_db.h
	@$(CC) -Wall -Wextra -std=c99 -D_GNU_SOURCE -O2 -Iinclude \
	    -DSTRICT_CHIP_DB=$(STRICT_CHIP_DB) \
	    tests/chip_db_canary.c -o $(CHIP_DB_CANARY_BIN)
	@./$(CHIP_DB_CANARY_BIN)

.PHONY: all clean test test-mocks .chip-db-canary .build-flags

# ------------------------------------------------------------------ #
# Test target: compile only hardware-independent units                #
# No mocks, no real library linkage required for the SUT code.        #
# ------------------------------------------------------------------ #

TEST_UNITS  = src/device/chip_db.c src/bypass/bypass.c src/util/log.c \
              src/util/env_config.c

# Windows builds need the POSIX shims (setenv/getenv/empty-env table)
# in the test binary too, otherwise the tests link against MinGW's own
# setenv, which deletes a variable set to an empty value.
ifeq ($(OS),Windows_NT)
TEST_UNITS += src/util/win32_compat.c
TEST_LDFLAGS = -lws2_32
endif

# Sections linked by both `make test` (hw-independent) and `make test-mocks`.
TEST_SECT_CORE = tests/test_main.c tests/test_parsing.c tests/test_chip_db.c \
                 tests/test_bypass_probe.c tests/test_constants.c \
                 tests/test_cert_extract.c tests/test_signer.c \
                 tests/test_env_config.c

# Sections that require the mocked hardware libraries -- only used by
# `make test-mocks`.  Include stub definitions of their entry points in
# TEST_SECT_STUBS so the hw-independent target still links.
TEST_SECT_MOCK = tests/test_ramdisk.c tests/test_ssh_jailbreak.c

# Aggregate for the mock build: real section bodies.
TEST_SECT     = $(TEST_SECT_CORE) $(TEST_SECT_MOCK)
TEST_TARGET   = tests/run_tests
TEST_CFLAGS   = $(CFLAGS) -Iinclude -Itests -DUNIT_TEST

test: $(TEST_TARGET)
	./$(TEST_TARGET)

# The hw-independent target replaces the mock-only sections with empty
# stubs so run_tests still finds run_ramdisk_tests / run_ssh_jailbreak_tests.
$(TEST_TARGET): $(TEST_SECT_CORE) $(TEST_UNITS) tests/mock_section_stubs.c
	$(CC) $(TEST_CFLAGS) -o $@ $^ $(TEST_LDFLAGS)

# ------------------------------------------------------------------ #
# Mock test target: full suite against mocked hardware libraries.     #
#                                                                    #
# Links the test sections + all tests/mocks/*.c + the production     #
# sources we want to exercise (everything under src/ except main.c   #
# and the hardware-specific checkm8/dfu exploit code).  The real     #
# hardware libs (libimobiledevice/libirecovery/libusb/libssh2/curl)  #
# are NOT linked -- the mocks satisfy those symbols.  libplist,      #
# openssl, and pthread remain real.                                  #
# ------------------------------------------------------------------ #

MOCK_SRCS    = $(shell find tests/mocks -name '*.c')
# Phase 3: pick up end-to-end integration test sources.  `find` is
# guarded so `make` still works before the directory exists.
INT_SRCS      = $(shell find tests/integration -name '*.c' 2>/dev/null)
# Production sources to include in the mock build.  We exclude:
#   - src/main.c (has its own main())
#   - src/exploit/* and src/device/usb_dfu.c (direct DFU/checkm8 h/w code)
MOCK_SUT_SRCS = $(shell find src -name '*.c' \
                  -not -path 'src/main.c' \
                  -not -path 'src/exploit/*' \
                  -not -path 'src/device/usb_dfu.c')
MOCK_ALL_SRCS = $(TEST_SECT) $(MOCK_SRCS) $(INT_SRCS) $(MOCK_SUT_SRCS)
MOCK_TARGET   = tests/run_mock_tests

# Only link libs that the SUT still needs at runtime and we did NOT mock.
MOCK_PKG_LIBS = libplist-2.0 openssl
# Headers-only pkg-config libs: symbols are mocked so we do NOT link them,
# but SUT sources still #include their public headers, so we need the
# include paths at compile time. libusb-1.0 lives under
# <prefix>/include/libusb-1.0/ on every distro; without the -I flag the
# `#include <libusb.h>` in include/device/device.h cannot be resolved.
MOCK_HEADER_LIBS = libusb-1.0 libimobiledevice-1.0 libirecovery-1.0 libssh2 libcurl
MOCK_CFLAGS   = -Wall -Wextra -std=c99 -D_GNU_SOURCE -O2 \
                $(shell pkg-config --cflags $(MOCK_PKG_LIBS) $(MOCK_HEADER_LIBS) 2>/dev/null) \
                -Iinclude -Itests -Itests/integration -Itests/mocks \
                -DTEST_MODE -DUNIT_TEST
ifeq ($(HAVE_PLIST_MEM_FREE),1)
    MOCK_CFLAGS += -DTP_PLIST_HAS_MEM_FREE=1
endif
ifeq ($(HAVE_PLIST_FROM_MEM4),1)
    MOCK_CFLAGS += -DTP_PLIST_HAS_FMT_ARG=1
endif
ifeq ($(HAVE_IRECV_NOTIFY),1)
    MOCK_CFLAGS += -DTP_IRECV_HAS_NOTIFY_FINISH=1
endif
MOCK_LDFLAGS  = $(shell pkg-config --libs $(MOCK_PKG_LIBS) 2>/dev/null)

# On Windows the mock build needs the same POSIX shims as the main build,
# and the mocked library functions must be declared without dllimport so
# the mock definitions satisfy the references (the real libraries are not
# linked here).  IRECV_API is overridable by design; libcurl uses
# CURL_STATICLIB for the same effect.
ifeq ($(OS),Windows_NT)
    MOCK_CFLAGS  += -Iinclude/compat/win32 -include compat/win32_compat.h -DIRECV_API= -DCURL_STATICLIB
    MOCK_LDFLAGS += -lws2_32
endif

test-mocks: $(MOCK_TARGET)
	./$(MOCK_TARGET)

$(MOCK_TARGET): $(MOCK_ALL_SRCS)
	$(CC) $(MOCK_CFLAGS) -o $@ $^ $(MOCK_LDFLAGS)

# ------------------------------------------------------------------ #
# Self-contained Windows distribution folder (exe + MinGW DLLs).     #
# ------------------------------------------------------------------ #
ifeq ($(OS),Windows_NT)
TR4MPASS_VERSION := $(shell sed -n 's/.*define TR4MPASS_VERSION "\(.*\)"/\1/p' include/tr4mpass.h)
DIST_DIR = dist
DIST_ZIP = $(DIST_DIR)/tr4mpass-$(TR4MPASS_VERSION)-windows-x64.zip

# ------------------------------------------------------------------ #
# Native Win32 GUI front-end.                                        #
#                                                                    #
# A small windows-subsystem program that runs tr4mpass.exe hidden    #
# and streams its output into a window.  It deliberately does not    #
# use the POSIX compatibility headers, so it is compiled with its    #
# own flags instead of $(CFLAGS).                                     #
# ------------------------------------------------------------------ #
GUI_DIR    = tools/gui
GUI_SRC    = $(GUI_DIR)/tr4mpass_gui.c
GUI_RC     = $(GUI_DIR)/tr4mpass_gui.rc
GUI_RES    = $(GUI_DIR)/tr4mpass_gui.res
GUI_EXE    = tr4mpass-gui.exe
GUI_CFLAGS = -Wall -Wextra -std=c99 -O2
GUI_LDFLAGS = -mwindows -lcomctl32 -lgdi32 -luser32

gui: $(GUI_EXE)

$(GUI_EXE): $(GUI_SRC) $(GUI_RES)
	$(CC) $(GUI_CFLAGS) -o $@ $(GUI_SRC) $(GUI_RES) $(GUI_LDFLAGS)

$(GUI_RES): $(GUI_RC) $(GUI_DIR)/tr4mpass_gui.manifest include/tr4mpass.h
	$(WINDRES) -Iinclude -I$(GUI_DIR) -O coff -o $@ $(GUI_RC)

dist: $(TARGET) gui
	sh scripts/package-win.sh $(DIST_DIR)

# UCRT64 has no zip binary, so archive with PowerShell.
zip: dist
	powershell -NoProfile -Command "Compress-Archive -Path '$(DIST_DIR)/tr4mpass.exe','$(DIST_DIR)/tr4mpass-gui.exe','$(DIST_DIR)/*.dll','$(DIST_DIR)/start.ps1','$(DIST_DIR)/README.txt' -DestinationPath '$(DIST_ZIP)' -Force"

# ------------------------------------------------------------------ #
# Single-file distribution.                                          #
#                                                                    #
# The tool cannot be linked statically (dllimport-only import libs), #
# so the one-file exe is a small launcher with the dist payload      #
# appended.  It unpacks on first run and then starts tr4mpass.exe.   #
# ------------------------------------------------------------------ #
ONEFILE_DIR   = build/onefile
ONEFILE_LAUNCHER = $(ONEFILE_DIR)/tr4mpass-launcher.exe
ONEFILE_EXE   = $(DIST_DIR)/tr4mpass-$(TR4MPASS_VERSION)-windows-x64-onefile.exe

onefile: zip
	mkdir -p $(ONEFILE_DIR)
	$(CC) -Wall -Wextra -std=c99 -O2 -o $(ONEFILE_LAUNCHER) tools/onefile/launcher.c \
	    -lshell32 -luser32 -static
	powershell -NoProfile -ExecutionPolicy Bypass -File scripts/onefile/build_payload.ps1 \
	    -Launcher '$(ONEFILE_LAUNCHER)' -Payload '$(DIST_ZIP)' -Output '$(ONEFILE_EXE)'

.PHONY: dist zip onefile gui
endif
