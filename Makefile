# mini-midnight-commander (mmc) - static, dependency-free two-panel file manager
#
#   make            static binary using musl-gcc if available, else gcc -static (glibc)
#   make dynamic    regular dynamically linked build (for development)
#   make debug      ASan + UBSan build (bin/mmc-debug)
#   make test       run the pty-driven test suite against bin/mmc
#   make install    copy bin/mmc to $(PREFIX)/bin (default /usr/local)

PREFIX  ?= /usr/local
SRC     := $(wildcard src/*.c)
HDR     := $(wildcard src/*.h)

MUSL_CC := $(shell command -v musl-gcc 2>/dev/null)
ifeq ($(origin CC),default)
  ifneq ($(MUSL_CC),)
    CC := musl-gcc
  else
    CC := gcc
  endif
endif

CSTD    := -std=gnu11
WARN    := -Wall -Wextra -Wformat=2 -Wshadow -Wundef -Wpointer-arith -Wstrict-prototypes \
           -Wmissing-prototypes -Wold-style-definition -Wimplicit-fallthrough \
           -Wno-format-nonliteral -Wno-missing-field-initializers
WERR    := -Werror=format-security -Werror=implicit-function-declaration -Werror=return-type \
           -Werror=incompatible-pointer-types
CFLAGS  ?= -O2
CFLAGS  += $(CSTD) $(WARN) $(WERR) -D_FORTIFY_SOURCE=2 -fstack-protector-strong
VERSION := $(shell git describe --tags --always --dirty 2>/dev/null || echo dev)
CFLAGS  += -DMMC_VERSION=\"$(VERSION)\"

.PHONY: all dynamic debug test install clean
.DELETE_ON_ERROR:

all: bin/mmc

bin/mmc: $(SRC) $(HDR)
	@mkdir -p bin
	$(CC) $(CFLAGS) -static -o $@ $(SRC) $(LDFLAGS)
	@strip $@ 2>/dev/null || true
	@echo "built $@ with $(CC) (static)"

dynamic: $(SRC) $(HDR)
	@mkdir -p bin
	$(CC) $(CFLAGS) -o bin/mmc $(SRC) $(LDFLAGS)

debug: $(SRC) $(HDR)
	@mkdir -p bin
	gcc $(CSTD) $(WARN) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -DMMC_VERSION=\"debug\" -o bin/mmc-debug $(SRC)

test: bin/mmc
	@python3 tests/run_tests.py bin/mmc

install: bin/mmc
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 bin/mmc $(DESTDIR)$(PREFIX)/bin/mmc

clean:
	rm -rf bin
