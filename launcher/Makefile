CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
OUT = ../build/stacklinux-launcher
X11_PREFIX ?= $(if $(STACKLINUX_SYS),$(STACKLINUX_SYS),../.toolchain/sys)
X11_CFLAGS = $(if $(X11_PREFIX),-I$(X11_PREFIX)/usr/include,)
X11_LDFLAGS = $(if $(X11_PREFIX),-L$(X11_PREFIX)/usr/lib/x86_64-linux-gnu,)
PKG_CONFIG ?= pkg-config
XFT_AVAILABLE := $(shell $(PKG_CONFIG) --exists xft 2>/dev/null && echo yes)

ifeq ($(XFT_AVAILABLE),yes)
XFT_CFLAGS := $(shell $(PKG_CONFIG) --cflags xft)
XFT_LIBS := $(shell $(PKG_CONFIG) --libs xft)
XFT_DEFINE := -DHAVE_XFT
endif

all: $(OUT)

$(OUT): stacklinux-launcher.cpp
	mkdir -p ../build
	$(CXX) $(CXXFLAGS) $(X11_CFLAGS) $(XFT_CFLAGS) $(XFT_DEFINE) -o $(OUT) stacklinux-launcher.cpp $(X11_LDFLAGS) -lX11 -lpthread $(XFT_LIBS)

clean:
	rm -f $(OUT)

.PHONY: all clean
