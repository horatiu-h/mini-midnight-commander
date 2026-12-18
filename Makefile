# mini-midnight-commander (mmc) - static, dependency-free two-panel file manager
#
#   make            Linux: static binary using musl-gcc if available, else gcc -static (glibc)
#                   macOS: Apple clang, linked only against libSystem (Apple has no static executables)
#   make dynamic    regular dynamically linked build (for development)
#   make debug      ASan + UBSan build (bin/mmc-debug)
#   make test       run the pty-driven test suite against bin/mmc
#   make install    copy bin/mmc to $(PREFIX)/bin (default /usr/local)
#   make dist       release files in dist/: bare binary, tarball with docs, SHA256SUMS

PREFIX  ?= /usr/local
SRC     := $(wildcard src/*.c)
HDR     := $(wildcard src/*.h)

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
  # macOS supports no fully static executables; libSystem is present on every Mac
  ifeq ($(origin CC),default)
    CC := cc
  endif
  OS       := macos
  STATIC   :=
  STRIP    := strip -x
  LINKDESC := dynamic, libSystem only
  SANCC    := cc
  TAROWN   := --uid 0 --gid 0
  SHA256   := shasum -a 256
else
  MUSL_CC := $(shell command -v musl-gcc 2>/dev/null)
  ifeq ($(origin CC),default)
    ifneq ($(MUSL_CC),)
      CC := musl-gcc
    else
      CC := gcc
    endif
  endif
  OS       := linux
  STATIC   := -static
  STRIP    := strip
  LINKDESC := static
  SANCC    := gcc
  TAROWN   := --owner=0 --group=0
  SHA256   := sha256sum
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

.PHONY: all dynamic debug test install dist clean
.DELETE_ON_ERROR:

all: bin/mmc

bin/mmc: $(SRC) $(HDR)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(STATIC) -o $@ $(SRC) $(LDFLAGS)
	@$(STRIP) $@ 2>/dev/null || true
	@echo "built $@ with $(CC) ($(LINKDESC))"

dynamic: $(SRC) $(HDR)
	@mkdir -p bin
	$(CC) $(CFLAGS) -o bin/mmc $(SRC) $(LDFLAGS)

debug: $(SRC) $(HDR)
	@mkdir -p bin
	$(SANCC) $(CSTD) $(WARN) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -DMMC_VERSION=\"debug\" -o bin/mmc-debug $(SRC)

test: bin/mmc
	@python3 tests/run_tests.py bin/mmc

install: bin/mmc
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 bin/mmc $(DESTDIR)$(PREFIX)/bin/mmc

ARCH    := $(shell uname -m)
DISTDIR := dist
PKG     := mmc-$(VERSION)-$(OS)-$(ARCH)

dist: bin/mmc
	@rm -rf $(DISTDIR) && mkdir -p $(DISTDIR)/$(PKG)
	cp bin/mmc $(DISTDIR)/mmc-$(OS)-$(ARCH)
	cp -r bin/mmc README.md LICENSE docs $(DISTDIR)/$(PKG)/
	COPYFILE_DISABLE=1 tar -C $(DISTDIR) $(TAROWN) -czf $(DISTDIR)/$(PKG).tar.gz $(PKG)
	rm -rf $(DISTDIR)/$(PKG)
	cd $(DISTDIR) && $(SHA256) mmc-$(OS)-$(ARCH) $(PKG).tar.gz > SHA256SUMS
	@ls -l $(DISTDIR)

clean:
	rm -rf bin dist
