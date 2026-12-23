# dwm-modern-fm build configuration

VERSION  = 0.1.0

PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin
APPDIR  ?= $(PREFIX)/share/applications

CC      ?= cc
CFLAGS  ?= -O2
CPPFLAGS ?=
LDFLAGS ?=

FM_CPPFLAGS = -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -DVERSION=\"$(VERSION)\" -Isrc $(CPPFLAGS)
FM_CFLAGS   = -std=c11 -MMD -MP -Wall -Wextra -Wno-unused-parameter $(CFLAGS)
FM_LDFLAGS  = $(LDFLAGS)
