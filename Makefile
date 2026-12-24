CC      ?= cc
GLUEDIR ?= ../huruverb/glue
CFLAGS  ?= -O2 -g -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L -fno-math-errno
CFLAGS  += -I$(GLUEDIR) -Isrc
LDLIBS  ?= -lm
# Keep in sync with project(VERSION ...) in CMakeLists.txt.
VERSION ?= 0.2.0
CFLAGS  += -DHURUKEY_VERSION=\"$(VERSION)\"

PREFIX    ?= $(HOME)/.local
BINDIR    ?= $(PREFIX)/bin
LADSPADIR ?= $(PREFIX)/lib/ladspa
DATADIR   ?= $(PREFIX)/share
APPDIR    ?= $(DATADIR)/applications
ICONDIR   ?= $(DATADIR)/icons/hicolor/scalable/apps

SRC_COMMON = src/hurukey_dsp.c src/hurukey_shared.c \
             $(GLUEDIR)/glue_shared.c $(GLUEDIR)/glue_spectrum.c
HDRS       = src/hurukey_dsp.h src/hurukey_shared.h \
             $(GLUEDIR)/glue_shared.h $(GLUEDIR)/glue_spectrum.h \
             $(GLUEDIR)/glue_ladspa.h

all: hurukey hurukey.so tools/synth_harness tools/shared_lifecycle_check tools/cli_push_check


hurukey: src/hurukey_cli.c $(SRC_COMMON) $(HDRS)
	$(CC) $(CFLAGS) -o $@ src/hurukey_cli.c $(SRC_COMMON) $(LDLIBS)

hurukey.so: src/hurukey_ladspa.c $(SRC_COMMON) $(HDRS) src/ladspa_min.h $(GLUEDIR)/glue_ladspa.c
	$(CC) $(CFLAGS) -fPIC -shared -o $@ src/hurukey_ladspa.c $(SRC_COMMON) $(GLUEDIR)/glue_ladspa.c $(LDLIBS)

# DSP core checks: pitch, waveforms, envelopes, filter, LFO, limiter, voices.
tools/synth_harness: tools/synth_harness.c $(SRC_COMMON) $(HDRS)
	$(CC) $(CFLAGS) -o $@ tools/synth_harness.c $(SRC_COMMON) $(LDLIBS)

tools/shared_lifecycle_check: tools/shared_lifecycle_check.c $(SRC_COMMON) $(HDRS)
	$(CC) $(CFLAGS) -o $@ tools/shared_lifecycle_check.c $(SRC_COMMON) $(LDLIBS)

# Loads hurukey.so like PipeWire does: bypass bit-exact, input passthrough,
# live params + MIDI ring through the shared file.
tools/host_check: tools/host_check.c $(SRC_COMMON) $(HDRS) src/ladspa_min.h
	$(CC) $(CFLAGS) -o $@ tools/host_check.c $(SRC_COMMON) -ldl $(LDLIBS)

# The CLI's live MIDI injection (--push-note/--push-all-off) against a
# throwaway $HURUKEY_SHARED, popped through the shared API.
tools/cli_push_check: tools/cli_push_check.c src/hurukey_shared.c src/hurukey_shared.h \
                      $(GLUEDIR)/glue_shared.c $(GLUEDIR)/glue_shared.h
	$(CC) $(CFLAGS) -o $@ tools/cli_push_check.c src/hurukey_shared.c $(GLUEDIR)/glue_shared.c $(LDLIBS)

install: all
	install -d $(LADSPADIR) $(BINDIR)
	install -m 755 hurukey.so $(LADSPADIR)/hurukey.so
	install -m 755 hurukey    $(BINDIR)/hurukey
	sed -e 's|^PLUGIN=.*|PLUGIN="$(LADSPADIR)/hurukey.so"|' -e 's|^BIN=.*|BIN="$(BINDIR)/hurukey"|' bin/hurukey-ctl > $(BINDIR)/.hurukey-ctl.tmp
	chmod 755 $(BINDIR)/.hurukey-ctl.tmp
	mv $(BINDIR)/.hurukey-ctl.tmp $(BINDIR)/hurukey-ctl

install-gui: gui
	install -d $(BINDIR) $(APPDIR) $(ICONDIR)
	install -m 755 build/hurukey-gui $(BINDIR)/hurukey-gui
	install -m 644 pkgbuild/hurukey-gui.desktop $(APPDIR)/hurukey-gui.desktop
	install -m 644 pkgbuild/hurukey-gui.svg $(ICONDIR)/hurukey-gui.svg

gui:
	./bin/gui-build

gui-test:
	./bin/gui-test

check: all tools/host_check tools/cli_push_check
	./tools/synth_harness
	./tools/shared_lifecycle_check
	./tools/host_check ./hurukey.so
	./tools/cli_push_check ./hurukey
	./bin/ctl-check

# Loads the chain into a private PipeWire daemon (not part of check: under the
# sanitizer pass it would load an ASan .so into a non-instrumented pipewire).
chain-test: hurukey hurukey.so
	./bin/chain-check

clean:
	rm -f hurukey hurukey.so tools/synth_harness tools/host_check \
	      tools/shared_lifecycle_check tools/cli_push_check
	rm -rf build

.PHONY: all install install-gui gui gui-test check chain-test clean
