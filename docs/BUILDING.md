# Building, testing and releasing mmc

## Requirements

- A C compiler: `musl-gcc` (recommended) or `gcc`. Nothing else: mmc uses only the C library and
  Linux system calls.
- GNU make.
- Python 3 (standard library only) to run the tests.

On Debian or Ubuntu:

```console
$ sudo apt install build-essential musl-tools python3
```

On other distributions install the package that provides `musl-gcc`, or build with `gcc -static`, which
needs the static C library package (`glibc-static` on Fedora/RHEL). On Alpine, plain `gcc` already links
against musl: `apk add build-base python3`.

## Make targets

| Command | Result |
|---|---|
| `make` | `bin/mmc`: static, stripped. Uses `musl-gcc` if it is on `PATH`, else `gcc -static` |
| `make CC=gcc` | force the glibc static build |
| `make dynamic` | dynamically linked `bin/mmc`, for development |
| `make debug` | `bin/mmc-debug` with AddressSanitizer and UndefinedBehaviorSanitizer |
| `make test` | build and run the test suite against `bin/mmc` |
| `make install` | copy to `$(PREFIX)/bin` (default `/usr/local`; `DESTDIR` is honoured) |
| `make dist` | release files in `dist/` (see [Releasing](#releasing)) |
| `make clean` | remove `bin/` and `dist/` |

The version printed by `mmc -V` and shown in the menu bar comes from `git describe --tags --always
--dirty` at build time (`dev` outside a git checkout). Override it with `make VERSION=1.2.3`.

### musl or glibc

| | musl (`musl-gcc`) | glibc (`gcc -static`) |
|---|---|---|
| binary size | ~190 KB | ~1.1 MB |
| warnings | none | none (mmc avoids NSS calls such as `getpwnam`) |
| behaviour | identical | identical |

Both pass the same test suite. musl is preferred for releases because the binary is small and the
static build has no NSS caveats.

### Other architectures

mmc has no architecture-specific code. Build it on the target machine, or with a cross compiler:

```console
$ make CC=aarch64-linux-musl-gcc          # musl.cc / musl-cross-make toolchains
$ make CC=aarch64-linux-gnu-gcc           # Debian's gcc-aarch64-linux-gnu, glibc static
$ make CC="zig cc -target aarch64-linux-musl"
```

`strip` in the Makefile is the host's and silently fails on foreign binaries; strip with the cross
toolchain's `strip` if size matters.

### Compiler flags

`CFLAGS` defaults to `-O2` and always gets `-std=gnu11`, a strict warning set (`-Wall -Wextra -Wshadow
-Wformat=2 ...`), errors for implicit declarations and format-security problems, `-D_FORTIFY_SOURCE=2` and
`-fstack-protector-strong`. The code builds without warnings on gcc 13 with both C libraries.

## Testing

```console
$ make test
$ make debug && python3 tests/run_tests.py bin/mmc-debug
```

`tests/run_tests.py` starts mmc in a pseudo-terminal (`pty.fork`), sets the window size, sends key
sequences and SGR mouse events, and checks:

- the **screen**, through a small terminal emulator built into the script that understands the sequences
  mmc emits (cursor positioning, colours, clear, alternate screen);
- the **file system**, for every operation that changes it.

It covers drawing (markers, Unicode names, menu and key bars), mkdir, copy (single, overwrite prompt,
marked files, recursive), move, rename in place, delete (file and recursive), viewer (text, search,
hex, binary detection), editor (edit, save, cut, new file, quit prompt, trailing newline), command
line (`cd`, `cd -`, running commands), select/unselect by pattern, find file, menus, help, command
list, mouse (double click, wheel, right click, key bar), resize, quit and terminal restore, `-P`, ASCII
and black-and-white modes, and Esc+digit function keys.

When running the sanitizer build, reports are printed into the pseudo-terminal, not to your terminal.
To see them:

```console
$ ASAN_OPTIONS=log_path=/tmp/asan UBSAN_OPTIONS=log_path=/tmp/asan \
    python3 tests/run_tests.py bin/mmc-debug; cat /tmp/asan.* 2>/dev/null
```

No files means no errors and no leaks.

## Source layout

| File | Contents |
|---|---|
| `src/mmc.h` | shared declarations, key codes, colour slots, data structures |
| `src/term.c` | raw mode, signals, screen buffers and diff flushing, colour table, key and mouse decoding |
| `src/ui.c` | message boxes, input line editor, input dialog, list picker, progress window, key bar |
| `src/panel.c` | loading, sorting, marking and drawing directory panels |
| `src/fileops.c` | copy, move, delete, mkdir, rename, chmod, chown, symlink, directory sizes |
| `src/viewer.c` | text/hex viewer |
| `src/editor.c` | text editor |
| `src/find.c` | find file, compare directories |
| `src/main.c` | layout, menus, actions, key dispatch, command line, running commands, option parsing |
| `src/help.c` | the F1 help text |
| `src/util.c` | allocation, string buffers, UTF-8, character widths, paths, formatting, `/etc/passwd` lookup |

### Design notes

- **Terminal output** goes into a `back` cell buffer (code point, colour, width). `scr_flush` compares it
  with `front` (what the terminal shows), emits cursor moves, SGR colours and characters only for changed
  cells, and writes everything with one `write()`. The main loop and the editor skip drawing while input
  is queued, so pasting is fast.
- **Input** is decoded from a byte buffer by `key_read`. A lone Esc is recognised after a 40 ms pause;
  CSI and SS3 sequences, Linux console F-keys, xterm modifier parameters and SGR mouse reports are all
  parsed into one key code space (`KEY_F(n)`, `KEY_ALT(c)`, ...). SIGWINCH interrupts `poll()` and is
  returned as `KEY_RESIZE`.
- **Modal screens** (dialogs, viewer, editor, menus) run their own loops. Before drawing a dialog,
  `ui_redraw_bg()` repaints whatever is underneath through the `g_redraw_bg` callback, so dialogs survive
  a resize.
- **File operations** use plain `read`/`write` with a 1 MiB buffer (portable to any kernel and file
  system, and easy to report progress on), `lstat` everywhere, and remove partial targets on failure.
- **Wide characters**: `cp_width` has compact tables for zero-width (combining) and double-width (East
  Asian, emoji) ranges, so display widths do not depend on the C library's locale data, which static
  binaries often lack.

## Releasing

Release binaries are built by GitHub Actions ([`.github/workflows/release.yml`](../.github/workflows/release.yml)),
natively on Linux x86-64 (`ubuntu-24.04`) and ARM64 (`ubuntu-24.04-arm`) runners with `musl-tools`, and on macOS
Apple Silicon (`macos-15`) and Intel (`macos-15-intel`) runners with Apple clang. Each job checks the binary (static on
Linux; on macOS linked only against `libSystem` and built for macOS 11+ via `MACOSX_DEPLOYMENT_TARGET`), checks that it
reports the tag as its version, runs the full test suite on it, and uploads it to the release. A last job regenerates `SHA256SUMS` over every
asset of the release.

1. Make sure the tree is clean and the tests pass: `make clean && make test`.
2. Tag and push: `git tag -a v1.2.0 -m "mmc 1.2.0" && git push origin main --tags`.
3. Publish the release; the workflow starts by itself and attaches the binaries a few minutes later:

   ```console
   $ gh release create v1.2.0 --title "mmc v1.2.0" --notes-file NOTES.md
   $ gh run watch $(gh run list --workflow release.yml --limit 1 --json databaseId -q '.[0].databaseId')
   ```

Each release then holds, per platform (`linux-x86_64`, `linux-aarch64`, `macos-arm64`, `macos-x86_64`):

| File | Contents |
|---|---|
| `mmc-<os>-<arch>` | the bare binary (stable name, so `releases/latest/download/mmc-<os>-<arch>` always works) |
| `mmc-v1.2.0-<os>-<arch>.tar.gz` | binary, README, LICENSE and docs |
| `SHA256SUMS` | checksums of all of the above |

To rebuild only some binaries of an existing release (for example after adding an architecture):

```console
$ gh workflow run release.yml -f tag=v1.2.0 -f target=macos
# target: all, linux, macos, linux-x86_64, linux-aarch64, macos-arm64, macos-x86_64
# -f ref=<commit> builds another commit (e.g. a portability fix) while keeping the tag as the version string
```

`make dist` produces the same files for the local machine's architecture in `dist/`, for manual
releases or for testing the packaging.
