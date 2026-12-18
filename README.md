# mini-midnight-commander (`mmc`)

A two-panel file manager in the style of Midnight Commander, built as **one static Linux binary** of
about 190 KB. It is plain C with **no libraries**: no ncurses, no terminfo database, no glib, no runtime.
Copy the binary to any x86-64 or ARM64 Linux machine (an old server, a minimal container, a rescue system, an
air-gapped host) and run it.

```
  Left    File    Command    Options    Right                                    mmc v1.0.0
╔══ ~/projects/app ═══════════════════════════╗╔══ /var/backups ═════════════════════════════╗
║          Name↓         │ Size  │Modify time ║║          Name↓         │ Size  │Modify time ║
║/..                     │UP--DIR│Dec 17 23:32║║/..                     │UP--DIR│Dec 17 23:59║
║/src                    │  <DIR>│Dec 17 23:58║║ app-2026-12-01.tar.gz  │  41.2M│Dec  1 03:00║
║/tests                  │  <DIR>│Dec 18 00:00║║ app-2026-12-08.tar.gz  │  41.9M│Dec  8 03:00║
║ Makefile               │   1964│Dec 17 23:42║║                        │       │            ║
║*build.sh               │    512│Dec 17 23:40║║                        │       │            ║
║@latest                 │     11│Dec 17 23:41║║                        │       │            ║
╟────────────────────────┴───────┴────────────╢╟────────────────────────┴───────┴────────────╢
║Makefile                      1964 -rw-r--r--║║..                     UP--DIR drwxr-xr-x    ║
╚═══════════════════════════ 736G/878G (83%) ═╝╚═══════════════════════════ 736G/878G (83%) ═╝
user@host:~/projects/app$
1Help  2Menu  3View  4Edit  5Copy  6RenMov  7Mkdir  8Delete  9PullDn  10Quit
```

## Features

- **Two panels** with full, brief (two-column) and long (permissions, owner) listings; sort by name,
  extension, size or time, ascending or reversed; directories first; hidden files toggle; per-panel filter.
- **File operations**: copy (F5), move/rename (F6), make directory with parents (F7), delete (F8),
  rename in place, chmod, chown, symlink. Copy is recursive and keeps modes, timestamps, symlinks,
  FIFOs and (as root) ownership and device nodes. Moves use `rename()` and fall back to copy + delete
  across file systems. Progress window with totals and Esc to abort; overwrite prompts with
  Yes / No / All / None / Older / Abort; per-error Skip / Skip all / Retry / Abort.
- **Marking**: Insert or Ctrl-T, `+` / `-` select or unselect by shell pattern, `*` invert, right click.
- **Viewer** (F3): text with or without wrapping, hex mode (binary files open in it), search, go to line,
  offset or percentage. Files are memory-mapped, so multi-gigabyte files open instantly.
- **Editor** (F4): UTF-8 aware, search, search and replace, cut/paste lines, go to line; keeps the
  file's final newline (or its absence) and CRLF endings. `MMC_EDITOR=vim` switches F4 to an
  external editor.
- **Command line** under the panels: commands run with `/bin/sh` in the active panel's directory; `cd`
  is handled internally; Alt-Enter inserts the current name; command history (Alt-P / Alt-N).
- **Ctrl-O** opens an interactive shell; `exit` returns to mmc.
- **Find file** (Alt-?): recursive, by shell pattern and optional content.
- **Compare directories** (Ctrl-X d), **directory sizes** (Ctrl-Space), **quick search** (Ctrl-S),
  directory history (Alt-H), pull-down menus (F9) and a searchable command list (F2).
- **Mouse**: click, double-click, right click to mark, wheel, clickable menu bar and key bar.
- **Terminal handling**: resizes live, UTF-8 file names including double-width characters,
  an ASCII-only mode (`-a`) for consoles without Unicode, black and white mode (`-b`, or `NO_COLOR`).
  Uses only escape sequences that xterm-compatible terminals, the Linux console, tmux and screen all
  understand.

## Download

Prebuilt static binaries for **x86-64** (`mmc-linux-x86_64`) and **ARM64 / aarch64** (`mmc-linux-aarch64`:
Raspberry Pi 3/4/5 with a 64-bit OS, AWS Graviton, Ampere, ...). Any distribution, any glibc or musl,
no dependencies. This picks the right one for the machine:

```console
$ base=https://github.com/horatiu-h/mini-midnight-commander/releases/latest/download
$ f=mmc-linux-$(uname -m)                           # mmc-linux-x86_64 or mmc-linux-aarch64
$ curl -fL -O $base/$f -O $base/SHA256SUMS
$ sha256sum --ignore-missing -c SHA256SUMS          # mmc-linux-...: OK
$ install -m 755 $f ~/.local/bin/mmc                # or: sudo install -m 755 $f /usr/local/bin/mmc
$ mmc
```

On **macOS** (11 Big Sur or later) use `mmc-macos-arm64` (Apple Silicon) or `mmc-macos-x86_64` (Intel). Apple has no
fully static executables, so these link only against `libSystem`, which every Mac has; nothing else is needed:

```console
$ base=https://github.com/horatiu-h/mini-midnight-commander/releases/latest/download
$ f=mmc-macos-$(uname -m)                           # mmc-macos-arm64 or mmc-macos-x86_64
$ curl -fL -O $base/$f -O $base/SHA256SUMS
$ grep " $f\$" SHA256SUMS | shasum -a 256 -c        # mmc-macos-...: OK
$ install -m 755 $f /usr/local/bin/mmc
```

The macOS binaries are not signed by Apple. `curl` downloads are not quarantined; a file downloaded with a web browser
is, and Gatekeeper refuses to run it until you clear it with `xattr -d com.apple.quarantine <file>`.

On **Windows** there is no native build (mmc is built on Unix terminal and file APIs). Inside WSL, the Linux binary
works unchanged: run the Linux commands above in your WSL distribution.

Each release also has a tarball per platform with the binary, this README,
the license and the docs. All releases: <https://github.com/horatiu-h/mini-midnight-commander/releases>.

## Build from source

```console
$ git clone https://github.com/horatiu-h/mini-midnight-commander.git
$ cd mini-midnight-commander
$ make                 # static binary in bin/mmc (musl-gcc if installed, else gcc -static)
$ file bin/mmc
bin/mmc: ELF 64-bit LSB executable, x86-64, version 1 (SYSV), statically linked, stripped
$ make test            # optional: 55 checks in a pseudo-terminal
$ sudo make install    # optional: /usr/local/bin/mmc
```

On Debian/Ubuntu `sudo apt install musl-tools` provides `musl-gcc`, which produces the smallest binary
(~190 KB). Without it the Makefile falls back to `gcc -static` against glibc (~1.1 MB), which works just
as well. Other architectures (ARMv7, RISC-V, ...): build on the machine, or cross-compile, e.g.
`make CC=armv7l-linux-musleabihf-gcc`. Details: [docs/BUILDING.md](docs/BUILDING.md).

## Documentation

- [User guide](docs/USER-GUIDE.md): every feature explained, terminal notes, troubleshooting
- [Key reference](docs/KEYBINDINGS.md): every key in every context
- [Building, testing and releasing](docs/BUILDING.md): build options, cross-compiling, test suite, source layout
- [Changelog](CHANGELOG.md)
- Press **F1** inside mmc for the built-in help

## Usage

```
mmc [options] [left_dir [right_dir]]

  -a          ASCII line drawing (no Unicode box characters)
  -b          black and white
  -d          no mouse
  -u          force UTF-8 output (default: taken from LC_ALL / LC_CTYPE / LANG)
  -P file     write the last active directory to file on exit
  -V          print the version
  -h          help
```

To have your shell follow mmc's last directory on exit, add to `~/.bashrc`:

```sh
m() { local f; f=$(mktemp) && mmc -P "$f" "$@"; cd "$(cat "$f")"; rm -f "$f"; }
```

## Keys

Press **F1** inside mmc for the built-in help; [docs/KEYBINDINGS.md](docs/KEYBINDINGS.md) lists every key. On terminals without function keys, press **Esc then a
digit** (Esc 1 = F1, ... Esc 0 = F10).

| Key | Action |
|---|---|
| Tab | switch panel |
| Enter | enter directory / run executable / view file; runs the command line if it is not empty |
| Left, Backspace / Right | parent directory / enter directory (when the command line is empty) |
| Insert, Ctrl-T | mark and move down |
| `+` `-` `*` | select by pattern, unselect by pattern, invert |
| F3 / F4 | view / edit |
| F5 / F6 / F7 / F8 | copy / move / mkdir / delete |
| Shift-F4 / Shift-F6 | new file / rename in place |
| F9 / F2 | pull-down menu / command list |
| F10 | quit |
| Ctrl-S | quick search |
| Ctrl-O | shell |
| Ctrl-U | swap panels |
| Ctrl-R | reload |
| Ctrl-Space | directory size |
| Ctrl-X d / c / o / s | compare directories / chmod / chown / symlink |
| Ctrl-X p / t | put the path / the marked names on the command line |
| Alt-. | hidden files on/off |
| Alt-T | cycle full / brief / long listing |
| Alt-? | find file |
| Alt-H / Alt-C | directory history / quick cd |
| Alt-I / Alt-O | other panel: same directory / directory under the cursor |
| Alt-Enter | put the current name on the command line |
| Alt-P / Alt-N | previous / next command |

Panel type markers: `/` directory, `~` symlink to a directory, `@` symlink, `!` broken symlink,
`*` executable, `|` FIFO, `=` socket, `-` character device, `+` block device.

## How it works

| File | What it does |
|---|---|
| `src/term.c` | raw mode via termios, double-buffered cell grid with diff-based repaint, ANSI colours, key decoding (xterm, VT100 and Linux console sequences, SGR mouse), SIGWINCH |
| `src/panel.c` | directory reading (`fstatat`), sorting, marking, drawing the three listing modes |
| `src/fileops.c` | copy / move / delete engines with progress, overwrite and error dialogs |
| `src/viewer.c` | memory-mapped viewer, text and hex |
| `src/editor.c` | line-array editor |
| `src/ui.c` | dialogs, input line, list picker, progress window, key bar |
| `src/find.c` | find file and compare directories |
| `src/main.c` | layout, menus, key dispatch, command line, running commands and the shell |

## Testing

```console
$ make test                              # drives bin/mmc in a pseudo-terminal
$ make debug                             # ASan + UBSan build in bin/mmc-debug
$ python3 tests/run_tests.py bin/mmc-debug
```

The tests start mmc in a pseudo-terminal, send keys and mouse events, and check both the screen (through
a small built-in terminal emulator) and the file system. They need only Python 3's standard library.
See [docs/BUILDING.md](docs/BUILDING.md#testing).

## Limitations

- No virtual file systems: archives, FTP/SFTP and similar are not browsed as directories.
- No subshell: Ctrl-O starts a fresh shell, and a `cd` in it does not move the panel when you return.
  Use the command line's `cd`, or the `-P` wrapper above for the final directory.
- The editor has no undo and no block selection; for heavy editing set `MMC_EDITOR`.
- No settings file: options reset at each start.
- Linux only.

## License

GNU GPL v3, see [LICENSE](LICENSE). This is an independent, much smaller program written from scratch;
it shares no code with GNU Midnight Commander.
