CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
OUT = ../build/stacklinux-viewer
X11_PREFIX ?= $(if $(STACKLINUX_SYS),$(STACKLINUX_SYS),../.toolchain/sys)
X11_CFLAGS = $(if $(X11_PREFIX),-I$(X11_PREFIX)/usr/include,)
X11_LDFLAGS = $(if $(X11_PREFIX),-L$(X11_PREFIX)/usr/lib/x86_64-linux-gnu,)
X11_XEXT = $(if $(or $(wildcard $(X11_PREFIX)/usr/include/X11/extensions/XShm.h),$(wildcard /usr/include/X11/extensions/XShm.h)),-lXext,)

all: $(OUT)

$(OUT): stacklinux-viewer.cpp own_window_geometry.hpp keymap_profile.hpp ../daemon/src/frame_shm.hpp
	mkdir -p ../build
	$(CXX) $(CXXFLAGS) $(X11_CFLAGS) -o $(OUT) stacklinux-viewer.cpp $(X11_LDFLAGS) -lX11 $(X11_XEXT) -pthread

clean:
	rm -f $(OUT)

.PHONY: all clean
