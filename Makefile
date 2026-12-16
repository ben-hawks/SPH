# TinySPH -- parallel 2D smoothed particle hydrodynamics for Tiny Titan
#
#   make                      build for this machine (see PLATFORM below)
#   make PLATFORM=glfw        windowed/desktop build (X11/Wayland/macOS)
#   make PLATFORM=kms         fullscreen console build (Raspberry Pi OS Lite, no desktop)
#   make install PREFIX=/shared/apps/sph
#   make run NP=4             run locally with 4 MPI ranks (1 render + 3 compute)
#
# PLATFORM defaults to kms on Linux/ARM (Raspberry Pi) and glfw elsewhere.
# PI_TUNING=1 applies the original Raspberry Pi performance shortcuts
# (cheaper liquid rendering and solver); it defaults to on for kms builds.

CC       ?= mpicc
ifeq ($(origin CC),default)
CC        = mpicc
endif
PKG_CONFIG ?= pkg-config

UNAME_S  := $(shell uname -s)
UNAME_M  := $(shell uname -m)

ifeq ($(UNAME_S),Linux)
  ifneq ($(filter aarch64 arm64 armv7l armv6l,$(UNAME_M)),)
    PLATFORM ?= kms
  endif
endif
PLATFORM ?= glfw

ifeq ($(PLATFORM),kms)
  PI_TUNING ?= 1
else
  PI_TUNING ?= 0
endif

PREFIX   ?= /usr/local
DATADIR  ?= $(PREFIX)/share/tinytitan/sph

CFLAGS   ?= -O3 -ffast-math
CFLAGS   += -std=gnu11 -Wall -Wno-unused-variable -Wno-unused-but-set-variable \
            -Wno-unused-function -Wno-unused-result -Wno-pointer-sign -Wno-pointer-to-int-cast
CPPFLAGS += -DTT_DATA_DIR='"$(DATADIR)"'
LDLIBS   += -lm

SRC = ogl_utils.c dividers_gl.c liquid_gl.c exit_menu_gl.c image_gl.c cursor_gl.c \
      rectangle_gl.c lodepng.c background_gl.c font_gl.c particles_gl.c mover_gl.c \
      controls.c renderer.c geometry.c hash.c communication.c fluid.c tt_path.c

PKGS = freetype2

ifeq ($(PLATFORM),kms)
  SRC      += egl_utils.c tt_kms.c
  CPPFLAGS += -DGLES
  PKGS     += gbm libdrm egl glesv2
else ifeq ($(PLATFORM),glfw)
  SRC      += glfw_utils.c
  CPPFLAGS += -DGLFW
  PKGS     += glfw3
  ifeq ($(UNAME_S),Darwin)
    LDLIBS   += -framework OpenGL
  else
    CPPFLAGS += -DGLES
    PKGS     += glesv2
  endif
else
  $(error PLATFORM must be kms or glfw)
endif

ifeq ($(PI_TUNING),1)
  CPPFLAGS += -DTT_PI
endif

ifeq ($(LIGHT),1)
  SRC      += rgb_light.c
  CPPFLAGS += -DLIGHT
endif

CPPFLAGS += $(shell $(PKG_CONFIG) --cflags $(PKGS))
LDLIBS   += $(shell $(PKG_CONFIG) --libs $(PKGS))

BUILD := build/$(PLATFORM)
OBJ   := $(SRC:%.c=$(BUILD)/%.o)
# each platform links into its own build dir; bin/sph points at the latest
PROG  := $(BUILD)/sph
BIN   := bin/sph

.PHONY: all clean install uninstall run $(BIN)
all: $(BIN)

$(BIN): $(PROG)
	@mkdir -p bin
	ln -sf ../$(PROG) $(BIN)
	ln -sf sph bin/sph.out   # name used by older Tiny Titan scripts

$(PROG): $(OBJ)
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

$(BUILD)/%.o: src/%.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD):
	@mkdir -p $@

-include $(OBJ:.o=.d)

install: $(PROG)
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(DATADIR)/shaders $(DESTDIR)$(DATADIR)/images
	install -m 755 $(PROG) $(DESTDIR)$(PREFIX)/bin/sph
	install -m 644 shaders/*.vert shaders/*.frag $(DESTDIR)$(DATADIR)/shaders/
	install -m 644 images/*.png $(DESTDIR)$(DATADIR)/images/
	install -m 644 DroidSerif-Regular.ttf $(DESTDIR)$(DATADIR)/

uninstall:
	rm -rf $(DESTDIR)$(PREFIX)/bin/sph $(DESTDIR)$(DATADIR)

NP ?= 4
run: $(BIN)
	mpiexec -n $(NP) ./$(BIN)

clean:
	rm -rf build bin
