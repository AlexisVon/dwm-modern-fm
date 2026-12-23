include config.mk

BUILD_DIR = build
OBJ_DIR   = $(BUILD_DIR)/obj
BIN       = $(BUILD_DIR)/dwm-modern-fm

SRCS = src/config.c src/fs.c src/term.c src/main.c
OBJS = $(patsubst src/%.c,$(OBJ_DIR)/%.o,$(SRCS))
DEPS = $(OBJS:.o=.d)

.PHONY: all clean install uninstall

all: $(BIN)

$(BIN): $(OBJS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(FM_LDFLAGS) -o $@ $(OBJS)

$(OBJ_DIR)/%.o: src/%.c
	@mkdir -p $(OBJ_DIR)
	$(CC) $(FM_CFLAGS) $(FM_CPPFLAGS) -c -o $@ $<

install: $(BIN)
	install -Dm755 $(BIN) $(DESTDIR)$(BINDIR)/dwm-modern-fm
	install -Dm644 dwm-modern-fm.desktop $(DESTDIR)$(APPDIR)/dwm-modern-fm.desktop

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/dwm-modern-fm
	rm -f $(DESTDIR)$(APPDIR)/dwm-modern-fm.desktop

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
