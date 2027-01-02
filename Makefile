PKGS     = 'stackui >= 0.2.0' gtk4 gtksourceview-5
PREFIX   ?= /usr/local
LIBDIR   ?= $(PREFIX)/lib
INCDIR   ?= $(PREFIX)/include
DATADIR  ?= $(PREFIX)/share
LIBEXEC  ?= $(PREFIX)/lib/stack-theme
VERSION  = 0.1.5
SOVER    = 0
RE2C     ?= re2c
LEMON    ?= lemon
LEMPAR   ?= /usr/share/lemon/lempar.c

B = build
THEMEDIR = $(DATADIR)/stack-theme

CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra -D_GNU_SOURCE -DVERSION=\"$(VERSION)\" \
          -DDATADIR=\"$(THEMEDIR)\" -DLIBEXEC=\"$(LIBEXEC)\" -Iinclude -I$(B) -Ilib/core
PIC     = -fPIC -fvisibility=hidden
GTK_CFLAGS = $(shell pkg-config --cflags $(PKGS))
GTK_LIBS   = $(shell pkg-config --libs $(PKGS))

CORE_SRC = lib/core/util.c lib/core/color.c lib/core/eval.c lib/core/files.c
CORE_GEN = $(B)/lexer.c $(B)/grammar.c $(B)/builtin.c
CORE_HDR = lib/core/core.h lib/core/parse.h include/stack-theme/keys.def include/stack-theme/fonts.def
CORE_OBJ = $(patsubst lib/core/%.c,$(B)/core-%.o,$(CORE_SRC)) $(B)/core-lexer.o \
           $(B)/core-grammar.o $(B)/core-builtin.o

LIB      = $(B)/libstacktheme.so.$(VERSION)

all: $(LIB) $(B)/stack-theme $(B)/stack-theme-dialog $(B)/stack-theme-session client/stack-theme-defaults.h $(B)/stacktheme.pc

$(B):
	mkdir -p $(B)

# lemon writes grammar.c, grammar.h and grammar.out next to its input
$(B)/grammar.c $(B)/grammar.h: lib/core/grammar.y | $(B)
	cp lib/core/grammar.y $(B)/grammar.y
	$(LEMON) -q -T$(LEMPAR) $(B)/grammar.y

$(B)/lexer.c: lib/core/lexer.re | $(B)
	$(RE2C) -W -o $@ $<

# the built-in theme, as a C string
$(B)/builtin.c: themes/stack-dark.stack-theme | $(B)
	{ echo '/* generated from themes/stack-dark.stack-theme */'; \
	  echo 'const char st_builtin_text[] ='; \
	  sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/^/    "/' -e 's/$$/\\n"/' $<; \
	  echo ';'; } > $@

$(B)/core-%.o: lib/core/%.c $(CORE_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PIC) -c -o $@ $<

$(B)/core-lexer.o: $(B)/lexer.c $(B)/grammar.h $(CORE_HDR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PIC) -c -o $@ $<

# lemon's template has unused parameters and the like
$(B)/core-grammar.o: $(B)/grammar.c $(CORE_HDR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PIC) -Wno-unused-parameter -Wno-unused-variable -Wno-type-limits -c -o $@ $<

$(B)/core-builtin.o: $(B)/builtin.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PIC) -c -o $@ $<

$(B)/stack-theme.o: lib/stack-theme.c include/stack-theme.h $(CORE_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PIC) $(GTK_CFLAGS) -c -o $@ $<

$(B)/access.o: lib/access.c include/stack-theme.h $(CORE_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PIC) $(GTK_CFLAGS) -c -o $@ $<

$(B)/dialog.o: lib/dialog.c include/stack-theme.h $(CORE_HDR) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PIC) $(GTK_CFLAGS) -c -o $@ $<

$(LIB): $(B)/stack-theme.o $(B)/access.o $(B)/dialog.o $(CORE_OBJ)
	$(CC) $(LDFLAGS) -shared -Wl,-soname,libstacktheme.so.$(SOVER) -Wl,--no-undefined \
	    -o $@ $^ $(GTK_LIBS) -lacl -lm
	ln -sf libstacktheme.so.$(VERSION) $(B)/libstacktheme.so.$(SOVER)
	ln -sf libstacktheme.so.$(SOVER) $(B)/libstacktheme.so

$(B)/stack-theme: tool/main.c $(CORE_OBJ) $(CORE_HDR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tool/main.c $(CORE_OBJ) $(LDFLAGS) -lm

# the dialog on its own; `stack-theme dialog` runs it
$(B)/stack-theme-dialog: tool/dialog-main.c $(LIB) include/stack-theme.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -o $@ tool/dialog-main.c -L$(B) -lstacktheme \
	    -Wl,-rpath,'$$ORIGIN' $(GTK_LIBS) $(LDFLAGS)

# the session helper: swaybg and labwc; `stack-theme session` runs it
$(B)/stack-theme-session: tool/session-main.c $(LIB) include/stack-theme.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -o $@ tool/session-main.c -L$(B) -lstacktheme \
	    -Wl,-rpath,'$$ORIGIN' $(GTK_LIBS) $(LDFLAGS)

client/stack-theme-defaults.h: $(B)/stack-theme
	$(B)/stack-theme defaults-h > $@.tmp && mv $@.tmp $@

$(B)/stacktheme.pc: stacktheme.pc.in Makefile | $(B)
	sed -e 's|@PREFIX@|$(PREFIX)|' -e 's|@LIBDIR@|$(LIBDIR)|' -e 's|@INCDIR@|$(INCDIR)|' \
	    -e 's|@VERSION@|$(VERSION)|' $< > $@

$(B)/test-core: tests/test-core.c $(CORE_OBJ) $(CORE_HDR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tests/test-core.c $(CORE_OBJ) $(LDFLAGS) -lm

$(B)/test-lib: tests/test-lib.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -o $@ tests/test-lib.c -L$(B) -lstacktheme \
	    -Wl,-rpath,'$$ORIGIN' $(GTK_LIBS) $(LDFLAGS)

$(B)/test-client: tests/test-client.c client/stack-theme-client.h client/stack-theme-defaults.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -o $@ tests/test-client.c $(GTK_LIBS) -ldl

# the same, looking for a library that isn't there, installed or not
$(B)/test-client-none: tests/test-client.c client/stack-theme-client.h client/stack-theme-defaults.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -DSTACK_THEME_CLIENT_SONAME='"libstacktheme-none.so.0"' \
	    -o $@ tests/test-client.c $(GTK_LIBS) -ldl

check: $(B)/test-core $(B)/test-lib $(B)/test-client $(B)/test-client-none $(B)/stack-theme
	$(B)/test-core
	$(B)/test-lib
	rm -rf $(B)/test-home && mkdir -p $(B)/test-home
	HOME=$(CURDIR)/$(B)/test-home LD_LIBRARY_PATH=$(B) $(B)/test-client library
	HOME=$(CURDIR)/$(B)/test-home $(B)/test-client-none built-in
	STACK_THEME_DATADIR=themes $(B)/stack-theme check themes/*.stack-theme

# the core under AddressSanitizer and UBSan: the tests, then random mutations
# of the examples (ROUNDS=...)
SAN    = -fsanitize=address,undefined -fno-sanitize-recover=all -O1 -g
ROUNDS ?= 100000
SAN_SRC = $(CORE_SRC) $(B)/lexer.c $(B)/grammar.c $(B)/builtin.c

fuzz: $(SAN_SRC) tests/fuzz-core.c tests/test-core.c $(CORE_HDR) $(B)/grammar.h
	$(CC) $(SAN) -std=gnu11 -D_GNU_SOURCE -Iinclude -I$(B) -Ilib/core -w -o $(B)/test-core-san \
	    tests/test-core.c $(SAN_SRC) -lm
	$(CC) $(SAN) -std=gnu11 -D_GNU_SOURCE -Iinclude -I$(B) -Ilib/core -w -o $(B)/fuzz-core \
	    tests/fuzz-core.c $(SAN_SRC) -lm
	$(B)/test-core-san
	$(B)/fuzz-core $(ROUNDS)

install: all
	install -Dm755 $(LIB) $(DESTDIR)$(LIBDIR)/libstacktheme.so.$(VERSION)
	ln -sf libstacktheme.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libstacktheme.so.$(SOVER)
	ln -sf libstacktheme.so.$(SOVER) $(DESTDIR)$(LIBDIR)/libstacktheme.so
	install -Dm644 include/stack-theme.h $(DESTDIR)$(INCDIR)/stack-theme.h
	install -Dm644 include/stack-theme/keys.def $(DESTDIR)$(INCDIR)/stack-theme/keys.def
	install -Dm644 include/stack-theme/fonts.def $(DESTDIR)$(INCDIR)/stack-theme/fonts.def
	install -Dm644 $(B)/stacktheme.pc $(DESTDIR)$(LIBDIR)/pkgconfig/stacktheme.pc
	install -Dm755 $(B)/stack-theme $(DESTDIR)$(PREFIX)/bin/stack-theme
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -o $(B)/stack-theme-dialog.install tool/dialog-main.c \
	    -L$(B) -lstacktheme $(GTK_LIBS) $(LDFLAGS)
	install -Dm755 $(B)/stack-theme-dialog.install $(DESTDIR)$(LIBEXEC)/stack-theme-dialog
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GTK_CFLAGS) -o $(B)/stack-theme-session.install tool/session-main.c \
	    -L$(B) -lstacktheme $(GTK_LIBS) $(LDFLAGS)
	install -Dm755 $(B)/stack-theme-session.install $(DESTDIR)$(LIBEXEC)/stack-theme-session
	install -Dm644 themes/stack-theme.lang $(DESTDIR)$(THEMEDIR)/stack-theme.lang
	for f in themes/*.stack-theme; do \
	    install -Dm644 $$f $(DESTDIR)$(THEMEDIR)/$$(basename $$f); \
	done

uninstall:
	rm -f $(DESTDIR)$(LIBDIR)/libstacktheme.so* $(DESTDIR)$(LIBDIR)/pkgconfig/stacktheme.pc
	rm -f $(DESTDIR)$(INCDIR)/stack-theme.h $(DESTDIR)$(PREFIX)/bin/stack-theme
	rm -rf $(DESTDIR)$(INCDIR)/stack-theme $(DESTDIR)$(THEMEDIR) $(DESTDIR)$(LIBEXEC)

clean:
	rm -rf $(B)

.PHONY: all check fuzz install uninstall clean
