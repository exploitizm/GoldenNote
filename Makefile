# ps5-native-app-boilerplate - Linux/WSL build entry points.
# Copyright (C) 2026 BlackBearReloaded
# SPDX-License-Identifier: GPL-3.0-or-later

SHELL := /bin/bash
.DEFAULT_GOAL := app

-include .env

APP_DEFINITIONS ?=
APP_INCLUDE_PATHS ?=
APP_STATIC_ARCHIVES ?=
APP_IMPORT_STUBS ?= tooling/stubs/libSceVideodec2.so
APP_RUNTIME_MODULES ?=
# Empty selects the pinned ps5-opengl release (tools/fetch-opengl-sdk.sh).
PS5_OPENGL_PREFIX ?=

# The app always builds against ps5-opengl; user APP_* values append.
OPENGL_SDK := .deps/ps5-opengl/current
# Reject legacy PS5KAROKE_* build variables with a clear pointer to GOLDENNOTE_*.
OLD_BUILD_VARS := $(filter PS5KAROKE_%,$(.VARIABLES))
ifneq ($(OLD_BUILD_VARS),)
$(error Old build variable(s) set: $(OLD_BUILD_VARS). Use GOLDENNOTE_* instead (e.g. GOLDENNOTE_ONLINE_SERVER, GOLDENNOTE_UPDATE_FEED))
endif

# Online room server URL override. Unset uses src/online/server_address.hpp;
# set to another wss://... URL or empty (GOLDENNOTE_ONLINE_SERVER=) to override.
ifneq ($(origin GOLDENNOTE_ONLINE_SERVER),undefined)
export GOLDENNOTE_ONLINE_SERVER
endif
override APP_DEFINITIONS := $(strip GL_GLEXT_PROTOTYPES=1 $(APP_DEFINITIONS))
# dav1d decodes AV1 (docs/HARDWARE_DECODE.md); tools/setup-dav1d.sh builds it into .deps.
DAV1D := .deps/dav1d
override APP_INCLUDE_PATHS := $(strip src $(DAV1D)/include $(OPENGL_SDK)/include $(APP_INCLUDE_PATHS))
override APP_STATIC_ARCHIVES := $(strip .deps/ps5-opengl/libps5opengl-group.a \
	$(DAV1D)/lib/libdav1d.a $(APP_STATIC_ARCHIVES))
# tooling/stubs/libSceAgc.so is the SDK's libSceAgc stub plus the one name the vendored
# AGC runtime adds (see its source), so it stands in for the SDK's copy.
override APP_IMPORT_STUBS := $(strip tooling/stubs/libSceAgc.so \
	$(OPENGL_SDK)/lib/libSceAgcDriver.so $(APP_IMPORT_STUBS))
# The PacBrew packages this app links: curl for the network, OpenSSL for TLS,
# the ffmpeg libraries for the decoder (libavfilter for playback speed). A clean
# checkout (and CI) builds with these; an ignored .env can override the list.
PACBREW_PACKAGES ?= libcurl openssl libavformat libavcodec libavfilter libavutil libswscale libswresample
PACBREW_INCLUDE_PATHS ?=
PACBREW_STATIC_ARCHIVES ?=
PS5_HOST ?=
FTP_PORT ?= 2121
PS5_FTP_USER ?= anonymous
PS5_FTP_PASSWORD ?= codex
DEPLOY_DRY_RUN ?= 0
# 1 deletes files in the title's folder on the console that the build no longer has.
DEPLOY_PRUNE ?= 0
TITLE_ID ?=
APP_NAME ?=
APP_CATEGORY ?= game
CONTENT_SUFFIX ?=
HOST_CXX ?= clang++
HOST_TEST_CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror \
	-ffunction-sections -fdata-sections
HOST_TEST_LDFLAGS ?= -Wl,--gc-sections
GTEST_ARGS ?=
BUILD_JOBS ?= $(shell nproc 2>/dev/null || echo 2)
USE_CCACHE ?= 1
export BUILD_JOBS USE_CCACHE
SNAPSHOT_ARGS ?=
export SNAPSHOT_ARGS
export HOST_CXX HOST_TEST_CXXFLAGS HOST_TEST_LDFLAGS
export APP_DEFINITIONS APP_INCLUDE_PATHS APP_STATIC_ARCHIVES APP_IMPORT_STUBS APP_RUNTIME_MODULES
export PS5_OPENGL_PREFIX
export PACBREW_PACKAGES PACBREW_INCLUDE_PATHS PACBREW_STATIC_ARCHIVES
export PS5_HOST FTP_PORT PS5_FTP_USER PS5_FTP_PASSWORD DEPLOY_DRY_RUN DEPLOY_PRUNE
export TITLE_ID APP_NAME APP_CATEGORY CONTENT_SUFFIX

RUNTIME := runtime/libc.prx
RUNTIME_INPUTS := tools/rebuild-libc.sh tools/build-host-tools.sh tools/ninja-build.sh \
	$(wildcard tooling/native/*.cpp tooling/native/*.hpp) \
	$(wildcard tooling/native/runtime/*.txt)
HOST_UNIT_TEST := build/tests/unit_tests

.PHONY: pc run-pc ps4-deps ps4 ps4-diag deploy-ps4 all app build init doctor test test-deps test-unit test-integration test-online libc deps opengl dav1d host-snapshots smoke fonts pacbrew pacbrew-list assets-check format format-check tidy lint check deploy undeploy clean distclean help

all: app
build: app

init:
	@printf '%s\n' '==> [init] Configuring the application identity in sce_sys/param.json'
	@bash tools/init-project.sh sce_sys/param.json

doctor:
	@printf '%s\n' '==> [doctor] Checking the Linux/WSL host without changing it'
	@bash tools/doctor.sh

test: test-unit test-integration

test-deps:
	@printf '%s\n' '==> [test-deps] Fetching the pinned host-only GoogleTest source'
	@bash tools/setup-test-dependencies.sh >/dev/null

test-unit:
	@bash tools/build-tests.sh
	@printf '%s\n' '==> [test-unit] Running host-native GoogleTest application tests'
	@ASAN_OPTIONS=detect_leaks=1 LSAN_OPTIONS=suppressions=tests/unit/lsan.supp \
		UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		$(HOST_UNIT_TEST) --gtest_brief=1 $(GTEST_ARGS)

test-integration: test-phone
	@printf '%s\n' '==> [test-integration] Running host tooling integration tests'
	@python3 -m unittest discover -s tests -p 'test_*.py' -v

deps: test-deps
	@printf '%s\n' '==> [deps] Fetching declared native dependencies'
	@bash tools/setup-native-dependencies.sh
	@bash tools/setup-pacbrew-dependencies.sh --environment
	@bash tools/prepare-opengl.sh
	@bash tools/setup-dav1d.sh

opengl:
	@printf '%s\n' '==> [opengl] Preparing the ps5-opengl SDK link group'
	@bash tools/prepare-opengl.sh

pacbrew:
	@printf '%s\n' '==> [pacbrew] Fetching the pinned prebuilt ports sysroot'
	@bash tools/setup-pacbrew-dependencies.sh --all

pacbrew-list:
	@printf '%s\n' '==> [pacbrew] Listing available pkg-config modules'
	@bash tools/setup-pacbrew-dependencies.sh --list

assets-check:
	@printf '%s\n' '==> [assets] Validating icon, backgrounds, and selection audio'
	@bash tools/validate-assets.sh

audio-check:
	@printf '%s\n' '==> [audio] Validating sound effects and music'
	@python3 tools/audio-check.py

libc:
	@printf '%s\n' '==> [libc] Rebuilding and verifying the clean-room runtime'
	@bash tools/rebuild-libc.sh

$(RUNTIME): $(RUNTIME_INPUTS)
	@printf '%s\n' '==> [libc] Generating the missing or outdated runtime'
	@bash tools/rebuild-libc.sh

dav1d:
	@printf '%s\n' '==> [dav1d] Building the pinned dav1d into .deps/dav1d (once)'
	@bash tools/setup-dav1d.sh

app: $(RUNTIME) opengl dav1d
	@printf '%s\n' '==> [app] Compiling, linking, signing, and assembling the app folder'
	@bash tools/build.sh Folder

.PHONY: ps5-fpkg-deps ps5-fpkg
ps5-fpkg-deps:
	@bash tools/setup-ps5-fpkg.sh

ps5-fpkg: app
	@bash tools/build-ps5-fpkg.sh

deploy:
	@printf '%s\n' '==> [deploy] Building and publishing the app folder over FTP'
	@bash tools/deploy.sh

undeploy:
	@printf '%s\n' '==> [undeploy] Removing staged development files for this title over FTP'
	@bash tools/deploy.sh undeploy

format:
	@printf '%s\n' '==> [format] Formatting C and C++ sources'
	@bash tools/run_clang_format.sh

format-check:
	@printf '%s\n' '==> [format] Checking C and C++ formatting'
	@bash tools/run_clang_format.sh --check

tidy:
	@printf '%s\n' '==> [tidy] Running Clang static analysis'
	@bash tools/run_clang_tidy.sh

lint:
	@printf '%s\n' '==> [lint] Running source, metadata, and shell checks'
	@bash tools/lint.sh

check: lint test app

# SNAPSHOT_ARGS="<output dir> <screen id|all> [width height]" narrows the run.
SNAPSHOT_ARGS ?=
pc:
	@bash tools/build-pc.sh

.PHONY: linux-deb linux-rpm linux-flatpak windows-installer linux-package-game
linux-package-game:
	@PC_TEST=0 PC_ASAN=0 bash tools/build-pc.sh

linux-deb: linux-package-game
	@bash tools/package-deb.sh

linux-rpm: linux-package-game
	@bash tools/package-rpm.sh

linux-flatpak:
	@bash tools/package-flatpak.sh

windows-installer: windows
	@bash tools/windows-installer.sh

run-pc: pc
	@build/pc$(if $(filter 1,$(PC_ASAN)),-asan)/GoldenNote $(PC_ARGS)

ps4-deps:
	@printf '%s\n' '==> [ps4-deps] Fetching OpenOrbis PS4 toolchain, portlibs, dav1d, and OpenSSL'
	@bash tools/setup-ps4-deps.sh

ps4:
	@printf '%s\n' '==> [ps4] Building GoldenNote for PS4 (OpenOrbis + Piglet GLES2) and PKG'
	@bash tools/build-ps4.sh

ps4-diag:
	@printf '%s\n' '==> [ps4-diag] Building GoldenNote PS4 diagnostic PKG'
	@PS4_DIAG=1 bash tools/build-ps4.sh

deploy-ps4:
	@printf '%s\n' '==> [deploy-ps4] Uploading GoldenNote-PS4.pkg to PS4 over FTP'
	@bash tools/deploy-ps4.sh

host-snapshots:
	@printf '%s\n' '==> [host-snapshots] Running the tour on the PC, pictures in build/snapshots'
	@bash tools/host-snapshots.sh $(SNAPSHOT_ARGS)

# SMOKE_ARGS=login drives the device flow without a phone.
SMOKE_ARGS ?=
export SMOKE_ARGS
smoke:
	@printf '%s\n' '==> [smoke] Building and running the live network smoke test'
	@bash tools/smoke.sh $(SMOKE_ARGS)

fonts:
	@printf '%s\n' '==> [fonts] Baking SDF font atlases into assets/fonts'
	@bash tools/bake-fonts.sh

clean:
	@printf '%s\n' '==> [clean] Removing generated build outputs'
	@rm -rf -- build dist
	@rm -f -- $(RUNTIME)

distclean: clean
	@printf '%s\n' '==> [distclean] Removing downloaded dependency caches'
	@rm -rf -- .deps

help:
	@printf '%s\n' \
	  'make                 Generate libc.prx and build the app folder' \
	  'make ps5-fpkg-deps   Set up the optional PS5 package writer under build/' \
	  'make ps5-fpkg        Build and verify dist/GoldenNote-PS5.pkg (experimental)' \
	  'make opengl          Fetch/verify the ps5-opengl SDK and write its link group' \
	  'make dav1d           Build the pinned dav1d AV1 decoder into .deps/dav1d' \
	  'make pc              Build the Linux/WSL developer game' \
	  'make run-pc          Start it (PC_ARGS="--songs folder --data folder")' \
	  'make host-snapshots  Run the tour on the PC and write PNGs to build/snapshots' \
	  'make windows         Build the Windows program in dist/windows (from WSL, needs MSYS2)' \
	  'make windows-installer Build a per-user Windows setup EXE (WSL and Inno Setup 6)' \
	  'make linux-rpm       Build a native RPM for the build distribution' \
	  'make linux-flatpak   Build a Flatpak bundle using the Freedesktop SDK' \
	  'make linux-deb       Build a native Debian package for this Linux distribution' \
	  'make windows-tests   Build and run the unit tests as a Windows program' \
	  'make smoke           Build and run the live network smoke test (needs internet)' \
	  'make fonts           Rebake the SDF font atlases in assets/fonts' \
	  'make init TITLE_ID=PPSA12345 APP_NAME="My App"  Configure app identity' \
	  'make doctor          Check required and optional Linux/WSL tools' \
	  'make test            Run all host unit and integration tests' \
	  'make test-deps       Fetch verified host-only GoogleTest source' \
	  'make test-unit       Run host-native GoogleTest application tests' \
	  'make test-integration  Run host tooling integration tests' \
	  'make deps            Fetch native dependencies into .deps/' \
	  'make pacbrew         Fetch the pinned PacBrew ports sysroot' \
	  'make pacbrew-list    List PacBrew pkg-config module names' \
	  'make assets-check    Validate the current presentation assets' \
	  'make libc            Force a deterministic runtime/libc.prx rebuild' \
	  'make format          Apply the shared Clang formatting policy' \
	  'make format-check    Check formatting without modifying files' \
	  'make tidy            Run the shared Clang static-analysis policy' \
	  'make lint            Run format, tidy, metadata, and shell checks' \
	  'make check           Run lint and build the skeleton app' \
	  'make deploy PS5_HOST=<address>  Build and FTP-deploy the app folder' \
	  'make undeploy PS5_HOST=<address>  Remove this title from /data/homebrew' \
	  'Build variables:     APP_DEFINITIONS, APP_INCLUDE_PATHS, APP_STATIC_ARCHIVES, APP_IMPORT_STUBS, APP_RUNTIME_MODULES' \
	  'OpenGL SDK:          PS5_OPENGL_PREFIX=<sdk dir with manifest.sha256> (default: pinned release)' \
	  'PacBrew variables:   PACBREW_PACKAGES, PACBREW_INCLUDE_PATHS, PACBREW_STATIC_ARCHIVES' \
	  'Deploy variables:    FTP_PORT=2121, DEPLOY_DRY_RUN=0|1, DEPLOY_PRUNE=0|1 (1 deletes' \
	  '                     files in the title folder that the build no longer has)' \
	  'Local defaults:      Copy .env.example to the ignored .env file' \
	  'Build speed:         BUILD_JOBS defaults to all CPUs; USE_CCACHE=0 disables ccache' \
	  'make clean           Remove build/, dist/, and generated libc.prx' \
	  'make distclean       Also remove the ignored .deps/ cache'

# The Windows program, from WSL (docs/PC.md).
.PHONY: windows windows-tests
windows:
	@bash tools/build-windows.sh

windows-tests:
	@bash tools/build-windows.sh tests

# Singing with phones. What a PC lacks is skipped with a message: node and Python's playwright
# (`pip install playwright && playwright install chromium-headless-shell`; it brings a node
# along, NODE= can point at that one) and the packages of `make pc`.
NODE ?= node
PHONE_PYTHON ?= python3
PHONE_GAME_SOURCES := tests/phone/phone_game.cpp $(wildcard src/net/*.cpp) \
	$(addprefix src/audio/,phone_input.cpp voice_input.cpp bleed_gate.cpp mic_clock.cpp round_trip.cpp mixer.cpp) \
	src/app/sing_session.cpp $(addprefix src/karaoke/,chart.cpp pitch.cpp scoring.cpp timing.cpp timing_fit.cpp)
.PHONY: test-phone test-phone-server test-phone-threads test-phone-page test-phone-browser test-phone-pc
test-phone: test-phone-server test-phone-threads test-phone-page test-phone-browser test-phone-pc

test-phone-threads:
	@printf '%s\n' '==> [test-phone] Four phones beside the frame thread, ThreadSanitizer'
	@mkdir -p build/tests
	@$(HOST_CXX) -std=c++20 -O1 -g -pthread -Isrc -Wall -Wextra -Werror -fsanitize=thread \
	    $(PHONE_GAME_SOURCES) -lssl -lcrypto -o build/tests/phone_game
	@python3 tests/phone/pc_sing.py build/tests/phone_game
	@python3 tests/phone/pc_calibrate.py build/tests/phone_game

test-phone-page:
	@if command -v $(NODE) >/dev/null; then \
	    printf '%s\n' "==> [test-phone] The page's clocks and pitch in node"; \
	    $(NODE) --check assets/phone/phone.js && $(NODE) tests/phone/test_timing.js && $(NODE) tests/phone/test_pitch.js; \
	else printf '%s\n' '==> [test-phone] SKIPPED the tests of the page: no node (set NODE=)'; fi

test-phone-browser: test-phone-server
	@if $(PHONE_PYTHON) -c 'import playwright' 2>/dev/null; then \
	    printf '%s\n' '==> [test-phone] The page in Chromium'; \
	    $(PHONE_PYTHON) tests/phone/test_browser.py; \
	else printf '%s\n' '==> [test-phone] SKIPPED the page in Chromium: no playwright (set PHONE_PYTHON=)'; fi

test-phone-pc:
	@if ! pkg-config --exists sdl3 libavformat libavfilter dav1d libcurl openssl gl 2>/dev/null; then \
	    printf '%s\n' '==> [test-phone] SKIPPED singing in the PC build: its packages are missing (make pc lists them)'; \
	    exit 0; fi; \
	set -e; printf '%s\n' '==> [test-phone] Singing in the PC build'; \
	PC_TEST=1 bash tools/build-pc.sh >/dev/null; \
	python3 tests/phone/pc_sing.py; \
	if $(PHONE_PYTHON) -c 'import playwright' 2>/dev/null; then $(PHONE_PYTHON) tests/phone/pc_browser.py; \
	else printf '%s\n' '==> [test-phone] SKIPPED two tabs in the PC build: no playwright (set PHONE_PYTHON=)'; fi

test-phone-server:
	@mkdir -p build/tests
	@$(HOST_CXX) -std=c++20 -O1 -g -pthread -Isrc -Wall -Wextra -Werror \
	    -fsanitize=address,undefined tests/phone/phone_host_pc.cpp src/net/*.cpp \
	    -lssl -lcrypto -o build/tests/phone_host_pc
	@python3 tests/phone/test_server.py

# Without a room server on the internet: the real one runs on this PC (server/run.sh).
test-online:
	@printf '%s\n' '==> [test-online] Online rooms: the connection with sanitizers, and games against each other'
	@PC_TEST=1 bash tools/build-pc.sh >/dev/null
	@python3 tests/online/run_online.py $(ONLINE_SCENARIOS)


.PHONY: test-party party-host
party-host:
	@mkdir -p build/tests
	@$(CC) -O1 -c src/third_party/yyjson/yyjson.c -o build/tests/party_json.o
	@$(CC) -O1 -c src/update/self_update_sha256.c -o build/tests/party_hash.o
	@$(HOST_CXX) -std=c++20 -O1 -g -pthread -Isrc -DPARTY_TEST \
	    tests/phone/phone_host_pc.cpp src/net/*.cpp src/app/party.cpp src/app/party_protocol.cpp \
	    $(addprefix src/app/,audience.cpp game.cpp game_referee.cpp game_host.cpp cooperative.cpp sing_session.cpp modifiers.cpp modifier_schedule.cpp modifier_session.cpp championship.cpp championship_bracket.cpp championship_league.cpp championship_planner.cpp championship_scoring.cpp championship_campaign.cpp championship_store.cpp championship_host.cpp) \
	    src/audio/bleed_gate.cpp $(addprefix src/karaoke/,scoring.cpp timing_fit.cpp pitch.cpp) \
	    src/app/song_browser_model.cpp src/ui/components/grid_focus.cpp \
	    $(addprefix src/karaoke/,chart.cpp library.cpp timing.cpp fingerprint.cpp file_system.cpp text_fold.cpp) \
	    build/tests/party_json.o build/tests/party_hash.o -lssl -lcrypto -o build/tests/party_host

test-party: party-host
	@$(PHONE_PYTHON) tests/phone/test_party.py
