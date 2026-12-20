# Compiler

CC := gcc
CFLAGS := -std=c23 -Wall -Wextra -O2
CFLAGS += -D_GNU_SOURCE -Isrc -Ibuild/protocols
TARGET := build/lishell

PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

# Dependencies

PKGS := wayland-client cairo pangocairo glib-2.0 gio-unix-2.0 gdk-pixbuf-2.0 json-c xkbcommon libmpdclient libpipewire-0.3 pam libsystemd

CFLAGS += $(shell pkg-config --cflags $(PKGS))
LDLIBS := $(shell pkg-config --libs $(PKGS)) -lm

# Wayland protocols

WAYLAND := $(shell pkg-config --variable=pkgdatadir wayland-protocols)

XMLS := $(WAYLAND)/staging/ext-workspace/ext-workspace-v1.xml
XMLS += $(WAYLAND)/staging/ext-session-lock/ext-session-lock-v1.xml
XMLS += $(WAYLAND)/staging/fractional-scale/fractional-scale-v1.xml
XMLS += $(WAYLAND)/staging/cursor-shape/cursor-shape-v1.xml
XMLS += $(WAYLAND)/stable/tablet/tablet-v2.xml
XMLS += $(WAYLAND)/stable/viewporter/viewporter.xml
XMLS += $(WAYLAND)/stable/xdg-shell/xdg-shell.xml
XMLS += /usr/share/wlr-protocols/unstable/wlr-layer-shell-unstable-v1.xml

PROTOCOLS := $(basename $(notdir $(XMLS)))

HEADERS   := $(addprefix build/protocols/,$(addsuffix -client-protocol.h,$(PROTOCOLS)))
GENERATED := $(addprefix build/protocols/,$(addsuffix -protocol.c,$(PROTOCOLS)))

# Source files

SOURCES += $(shell find src -type f -name '*.c')

OBJECTS := $(patsubst src/%.c,build/obj/%.o,$(SOURCES))
OBJECTS += $(GENERATED:.c=.o)

DEPS := $(OBJECTS:.o=.d)

# Build

all: $(TARGET)

$(TARGET): $(OBJECTS)
	@$(CC) $(LDFLAGS) $^ -o $@ $(LDLIBS)

build/obj/%.o: src/%.c Makefile | $(HEADERS)
	@mkdir -p $(@D)
	@$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

build/protocols/%.o: build/protocols/%.c Makefile | $(HEADERS)
	@$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

run: $(TARGET)
	./$(TARGET)

install: $(TARGET)
	install -D -m 0755 "$(TARGET)" "$(DESTDIR)$(BINDIR)/lishell"

clean:
	rm -rf build

# Protocol generation

vpath %.xml $(sort $(dir $(XMLS)))

build/protocols/%-client-protocol.h: %.xml
	@mkdir -p $(@D)
	@echo "GEN $@"
	@wayland-scanner client-header $< $@

build/protocols/%-protocol.c: %.xml
	@mkdir -p $(@D)
	@echo "GEN $@"
	@wayland-scanner private-code $< $@

protocols: $(HEADERS) $(GENERATED)

# Clangd

flags: protocols
	@printf '%s\n' $(CFLAGS) > compile_flags.txt

# Make configuration

-include $(DEPS)

.SECONDARY: $(GENERATED)
.PHONY: all run install clean protocols flags
