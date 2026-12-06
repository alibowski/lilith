VERSION  = 1

PKG_CONFIG = pkg-config

PREFIX = /usr/local
MANDIR = $(PREFIX)/share/man
DATADIR = $(PREFIX)/share

# scenefx replaces the wlroots scene graph and renderer (blur, rounded
# corners, shadows); it must be linked before wlroots so its wlr_scene_*
# symbols win.
SCENEFX = scenefx-0.4
WLR_INCS = `$(PKG_CONFIG) --cflags $(SCENEFX) wlroots-0.19`
WLR_LIBS = `$(PKG_CONFIG) --libs $(SCENEFX) wlroots-0.19`

XWAYLAND = -DXWAYLAND
XLIBS = xcb xcb-icccm

CC = cc
