# mmc user guide

This guide walks through everything mmc does. For a compact list of every key see
[KEYBINDINGS.md](KEYBINDINGS.md); for building from source see [BUILDING.md](BUILDING.md).

- [Starting mmc](#starting-mmc)
- [The screen](#the-screen)
- [Moving around](#moving-around)
- [Marking files](#marking-files)
- [Copying, moving and deleting](#copying-moving-and-deleting)
- [Other file operations](#other-file-operations)
- [The viewer](#the-viewer)
- [The editor](#the-editor)
- [The command line and the shell](#the-command-line-and-the-shell)
- [Finding files](#finding-files)
- [Comparing directories and directory sizes](#comparing-directories-and-directory-sizes)
- [Menus](#menus)
- [Mouse](#mouse)
- [Dialogs and input fields](#dialogs-and-input-fields)
- [Terminals, colours and Unicode](#terminals-colours-and-unicode)
- [Following mmc's directory in your shell](#following-mmcs-directory-in-your-shell)
- [Troubleshooting](#troubleshooting)

## Starting mmc

```
mmc [options] [left_dir [right_dir]]
```

With no arguments both panels open in the current directory. With one directory both panels open
there; with two, the left and right panels open in each.

| Option | Effect |
|---|---|
| `-a` | ASCII line drawing (`+`, `-`, `|`) instead of Unicode box characters |
| `-b` | black and white (also when the `NO_COLOR` environment variable is set) |
| `-d` | do not enable mouse reporting |
| `-u` | force UTF-8 output even if the locale variables do not say UTF-8 |
| `-P file` | on exit, write the active panel's directory to `file` |
| `-V`, `--version` | print the version |
| `-h`, `--help` | print the option summary |

Environment variables:

| Variable | Effect |
|---|---|
| `LC_ALL`, `LC_CTYPE`, `LANG` | the first one set decides whether the terminal is UTF-8 (`...UTF-8` or `...utf8`) |
| `MMC_EDITOR` | command used by F4 instead of the internal editor, e.g. `vim` or `nano` |
| `SHELL` | shell started by Ctrl-O (falls back to `/bin/sh`) |
| `NO_COLOR` | non-empty: black and white |
| `HOME` | `~` in paths and for `cd` without arguments |

mmc needs a terminal on both standard input and standard output; it refuses to start otherwise.

## The screen

```
  Left    File    Command    Options    Right                       <- menu bar (F9)
╔══ ~/projects/app ════════════╗╔══ /var/backups ══════════════╗     <- panel titles: current directory
║      Name↓      │ Size  │... ║║      Name↓      │ Size  │... ║     <- column titles, arrow = sort column
║/..              │UP--DIR│    ║║/..              │UP--DIR│    ║
║/src             │  <DIR>│    ║║ backup.tar.gz   │  41.2M│    ║
║*build.sh        │    512│    ║║                 │       │    ║
╟─────────────────┴───────┴────╢╟─────────────────┴───────┴────╢
║build.sh       512 -rwxr-xr-x ║║..       UP--DIR drwxr-xr-x   ║     <- mini status: current entry
╚════════════ 736G/878G (83%) ═╝╚═════════════ 736G/878G (83%) ═╝     <- free / total space
user@host:~/projects/app$                                           <- command line
1Help 2Menu 3View 4Edit 5Copy 6RenMov 7Mkdir 8Delete 9PullDn 10Quit  <- function keys
```

The **active panel** has a highlighted title and shows the cursor bar. Operations act on it, and copy
and move use the other panel's directory as the default target.

The first column of each entry is a **type marker**:

| Marker | Meaning | Colour |
|---|---|---|
| `/` | directory | bright white |
| `~` | symbolic link to a directory | bright white |
| `@` | symbolic link to a file | normal |
| `!` | broken symbolic link | red |
| `*` | executable file | green |
| `|` | FIFO (named pipe) | magenta |
| `=` | socket | magenta |
| `-` | character device | magenta |
| `+` | block device | magenta |

Marked entries are yellow. A name that does not fit ends in a `~`.

The **Size** column shows `UP--DIR` for the parent entry, `<DIR>` (or `<LINK>`) for directories whose size
has not been computed, `major,minor` for devices, and otherwise the size, shortened with K/M/G/T when it
does not fit. **Modify time** shows the time of day for files changed in the last six months and the year
for older ones, as `ls -l` does.

The **mini status** line shows the current entry's name with its size and permissions, or for a symlink
its target. When entries are marked, the separator line above it shows their total size and count.

### Listing modes

Alt-T cycles through the three modes; the Left and Right menus set them per panel.

- **Full**: name, size, modification time.
- **Brief**: names only, in two columns. Left and Right move between columns.
- **Long**: permissions, owner, name, size, time. The active panel in long mode takes the whole width
  of the screen; Tab switches to the other panel as usual.

### Sorting and filtering

Left/Right menu, **Sort order...** chooses name, extension, size, modification time or unsorted
(directory order), and toggles reverse order. The column being sorted on has an arrow: `↓` ascending,
`↑` reversed. Directories are listed first unless you turn that off (Options menu); `..` is always
first. Name sorting ignores case.

**Filter...** shows only files matching a shell pattern such as `*.log`; directories always stay
visible so you can keep navigating. The pattern appears in the panel title in brackets, and it is
cleared when you change directory.

Alt-. shows or hides dot files (shown by default).

## Moving around

| Key | Action |
|---|---|
| Up / Down | previous / next entry |
| PgUp / PgDn | one screen up / down |
| Home / End | first / last entry (when the command line is empty) |
| Enter | open the entry: enter a directory, run an executable, view any other file |
| Left, Backspace | parent directory (when the command line is empty) |
| Right | enter the directory under the cursor (when the command line is empty) |
| Ctrl-PgUp / Ctrl-PgDn | parent directory / enter directory, always |
| Tab | switch to the other panel |
| Ctrl-U | swap the two panels |
| Alt-I | make the other panel show the same directory |
| Alt-O | make the other panel show the directory under the cursor |
| Alt-H | directory history: the last 50 directories you visited |
| Alt-C | quick cd: type a path (`~`, `..` and relative paths work) |
| Ctrl-R | reload the panel |

When you go up to the parent directory, the cursor lands on the directory you came from.

### Quick search

Ctrl-S (or Alt-S) starts quick search: type the beginning of a name and the cursor jumps to the first
entry that starts with it, ignoring case. A character that would match nothing is refused, so you always
stay on a match. Ctrl-S again jumps to the next match; Backspace removes a character; Enter opens the
entry; Esc or any movement key ends the search.

## Marking files

Most file operations work on the **marked** entries if there are any, otherwise on the entry under the
cursor.

| Key | Action |
|---|---|
| Insert or Ctrl-T | mark / unmark the current entry and move down |
| `+` | mark entries matching a shell pattern (asks for the pattern) |
| `-` | unmark entries matching a pattern |
| `*` | invert the marks on files |
| right mouse button | mark / unmark the clicked entry |

`+`, `-` and `*` only act when the command line is empty (otherwise they are typed into it). Patterns
use shell syntax: `*.txt`, `report-202?-*`, `[a-c]*`. A pattern matches **files only**; end it with `/`
to match directories (`*/` marks every directory).

## Copying, moving and deleting

### Copy (F5) and Move/Rename (F6)

mmc asks for the target, pre-filled with the other panel's directory. You can edit it:

- If the target is an **existing directory**, the entries are copied or moved into it under their own
  names.
- If you copy or move **one** entry and the target does not exist, it is the new name: F6 with a plain
  new name renames in place, and F5 with a new name makes a copy under that name.
- If you copy several entries to a path ending in `/` that does not exist yet, the directory is created.
- Relative targets are relative to the active panel's directory; `~` is your home directory.

Copying is recursive and keeps permissions, modification and access times, symbolic links (copied as
links, not followed), FIFOs, and when you are root also the owner, group and device nodes.

Moving uses `rename()`, which is instant on the same file system. Across file systems, or when a
directory is moved onto an existing directory, it copies and then removes the source, only after the
copy of that item succeeded.

While working, a progress window shows the current file with its own bar and the total bytes with a
second bar. **Esc** asks whether to abort. An aborted or failed file copy removes the partly written
target file, so you never keep a truncated copy by accident.

**When the target exists** you are asked, showing the size and date of both:

| Button | Effect |
|---|---|
| Yes | overwrite this one |
| No | skip this one |
| All | overwrite this and all following without asking |
| None | skip this and all following existing targets |
| Older | overwrite only targets older than the source, for this and all following |
| Abort | stop the whole operation |

A directory copied onto an existing directory is **merged**: its contents are copied into it, with the
same question for each existing file.

**When something fails** (permission denied, disk full, ...) the error dialog offers **Skip**,
**Skip all** (skip this and every later error silently), **Retry** and **Abort**.

mmc refuses to copy or move a directory into itself and an entry onto itself.

### Delete (F8)

F8 (or Delete when the command line is empty) asks once for confirmation, then deletes the marked
entries or the current one. Directories are deleted recursively, with a progress window and the same
error choices as copy. Symbolic links are deleted, never followed.

### Make directory (F7)

Enter a name. Paths with several levels such as `a/b/c` create every missing level, like `mkdir -p`. The
cursor moves to the new directory.

## Other file operations

| Key | Operation |
|---|---|
| Shift-F6 | **rename in place**: edit the current name |
| Shift-F4 | **new file**: enter a name and edit it (it is created when you save) |
| Ctrl-X c | **chmod**: enter octal permissions, e.g. `0644`, `755`, `4755`, for the marked entries or the current one |
| Ctrl-X o | **chown**: `user`, `user:group` or `:group`, names or numbers |
| Ctrl-X s | **symlink**: create a link to the current entry; asks for the target (pre-filled with its full path) and the link name (pre-filled in the other panel's directory) |

The same operations are in the File menu (F9).

## The viewer

F3 opens the file under the cursor (Enter does the same for non-executable files). On a directory F3
enters it.

The file is memory-mapped, so even multi-gigabyte files open instantly and use no extra memory. Files
that report no size, such as those in `/proc` and `/sys`, are read into memory (up to 256 MiB). Only
regular files can be viewed.

The top line shows the file name, the offset of the first visible byte, the size and the percentage.

| Key | Action |
|---|---|
| Up/Down, j/k | one line |
| PgUp/PgDn, b/Space | one screen |
| Home/End, g/G | start / end |
| Left/Right, h/l | scroll sideways (unwrapped text mode) |
| F2 or w | wrap long lines on / off (off by default for files, on for help) |
| F4 | hex mode on / off |
| F5 | go to: a line number, `0x1F00` (byte offset), or `75%` |
| F7 or / | search (case-insensitive); the match is highlighted |
| n or Shift-F7 | next match (wraps around to the start) |
| F1 | help |
| q, Esc, F3, F10 | close |

Text mode decodes UTF-8, expands tabs to 8 columns, hides the `\r` of CRLF line endings and shows other
control characters as `.`. Files containing NUL bytes in their first 8 KiB open in **hex mode**: offset,
16 bytes in hex (8 on narrow terminals) and the printable ASCII.

## The editor

F4 opens the current file in the internal editor (or in `$MMC_EDITOR` if set). Shift-F4 creates a new
file. Files up to 64 MiB can be edited.

The top line shows the path, `[*]` when there are unsaved changes, the line number, the line count and
the column.

| Key | Action |
|---|---|
| arrows, PgUp, PgDn | move |
| Home | first non-blank character, then column 1 |
| End | end of line |
| Ctrl-Home / Ctrl-End | start / end of the file |
| Ctrl-Left / Ctrl-Right | previous / next word |
| Enter, Backspace, Delete, Tab | as usual (Tab inserts a tab character) |
| F2 or Ctrl-S | save |
| F7 or Ctrl-F | search (case-insensitive) |
| Shift-F7 or Ctrl-N | find next |
| F4 or Ctrl-R | search and replace, asking Replace / All / Skip / Cancel at each match |
| F8 or Ctrl-Y | delete the current line |
| Ctrl-K | cut the current line; pressing it repeatedly collects several lines |
| Ctrl-U | paste the cut lines above the cursor |
| Ctrl-G or Alt-L | go to line |
| F1 | editor help |
| F10, Esc or Ctrl-Q | quit; with unsaved changes asks Save / Discard / Cancel |

Details that matter when editing configuration files:

- The file is written **in place** (truncated and rewritten), so its owner, permissions, hard links and
  ACLs stay as they were.
- If the file ended with a newline it still does; if it did not, none is added. New files get one.
- CRLF line endings are kept: the `\r` shows as a red `M` at the end of each line.
- Control characters are shown as red letters (`^A` appears as `A`), invalid UTF-8 as a red `?`;
  both are saved unchanged.
- There is no undo. For long editing sessions use `MMC_EDITOR`.

## The command line and the shell

Whatever you type that is not a panel key goes to the command line under the panels. Enter runs it with
`/bin/sh -c` in the **active panel's directory**; the screen switches to the normal terminal so you see
the output, then waits for a key. The exit status is shown when it is not zero. Both panels are reloaded
afterwards.

- `cd dir`, `cd` (home), `cd -` (previous directory), `cd ~/x` and `cd ..` change the active panel's
  directory instead of running a shell.
- `exit` quits mmc.
- Alt-Enter inserts the name under the cursor (quoted if it contains spaces or special characters).
- Ctrl-X p inserts the full path of the current entry; Ctrl-X t inserts all marked names.
- Alt-P / Alt-N step through previous commands; Alt-Shift-H shows the history as a list.
- Left, Right, Home, End, Backspace and Delete edit the command line when it is not empty; Ctrl-A, Ctrl-E,
  Ctrl-K, Ctrl-W and the other [input field keys](#dialogs-and-input-fields) also work.
- Esc or Ctrl-C clears it.

Enter on an **executable file** runs it as `./name` in the same way.

**Ctrl-O** starts an interactive shell (`$SHELL`) in the active panel's directory; type `exit` to come
back. The shell is a new process each time, so a `cd` inside it does not change the panel.

## Finding files

Alt-? (or Command menu, **Find file**) asks three things:

1. **Start at**: the directory to search, pre-filled with the active panel's.
2. **File name**: a shell pattern, `*` for any.
3. **Content**: text the file must contain (case-insensitive), or empty.

The search walks the tree without following symbolic links. Esc stops it and shows what was found so
far; at most 20,000 results are kept. Pick a result and press Enter: the active panel goes to its
directory with the cursor on it. Typing in the result list jumps to the first entry containing the text.

## Comparing directories and directory sizes

**Ctrl-X d** compares the two panels' files by name and marks, in each panel, the files that are missing
from the other panel or are newer or of a different size than their counterpart. Copy the marked files
across with F5 to synchronise.

**Ctrl-Space** computes the total size of the directory under the cursor, or of all marked directories,
and shows it in the Size column. Esc interrupts. The marked-total line includes computed directory sizes.

## Menus

**F9** opens the pull-down menus:

| Menu | Contents |
|---|---|
| Left / Right | listing mode, sort order, filter, directory history, quick cd, reload for that panel |
| File | view, edit, new file, copy, move, rename, mkdir, delete, chmod, chown, symlink, selection, exit |
| Command | find file, quick search, compare directories, directory size, swap panels, other-panel commands, command history, shell |
| Options | show hidden files, directories first, mouse support, help, about |

Left/Right switch menus, Up/Down choose, Enter runs, Esc closes. Typing the first letter of an item runs it.

**F2** shows every command in one list; type part of a name to jump to it.

## Mouse

| Action | Effect |
|---|---|
| click an entry | activates that panel and moves the cursor there |
| double-click | opens the entry (like Enter) |
| right-click | marks / unmarks the entry |
| wheel | scrolls three entries; also scrolls the viewer, the editor and lists |
| click the menu bar | opens that menu |
| click the function key bar | presses that key |
| click a dialog button | presses it |
| click in the editor | moves the cursor |

While mmc has the mouse, most terminals still let you select text by holding **Shift**. Start mmc with
`-d`, or turn mouse support off in the Options menu, to give the mouse back to the terminal.

## Dialogs and input fields

Dialog buttons: Left/Right or Tab choose, Enter presses the selected one, a button's hot letter presses
a button directly (the highlighted letter, or the first letter), Esc cancels.

Input fields (and the command line) support:

| Key | Action |
|---|---|
| Left/Right, Ctrl-B/Ctrl-F | move one character |
| Home/End, Ctrl-A/Ctrl-E | start / end |
| Ctrl-Left/Ctrl-Right, Alt-B/Alt-F | previous / next word |
| Backspace, Delete/Ctrl-D | delete a character |
| Ctrl-W, Alt-Backspace | delete the word before the cursor |
| Ctrl-K | delete to the end |
| Ctrl-U | delete to the start |

## Terminals, colours and Unicode

mmc draws with a small set of escape sequences that xterm and all its descendants (GNOME Terminal,
Konsole, Alacritty, kitty, Windows Terminal, iTerm2, PuTTY), the Linux text console, tmux and screen
understand. It needs no terminfo entry, so `TERM` does not matter.

- **Unicode**: when the locale says UTF-8, mmc draws Unicode box lines and shows UTF-8 file names,
  including double-width CJK characters and emoji. Otherwise it uses ASCII lines and shows non-ASCII
  bytes as `?`. Force either way with `-u` or `-a`.
- **Colours**: the classic blue Midnight Commander scheme using the 16 basic colours. `-b` or `NO_COLOR`
  switches to black and white, with reverse video for the cursor bar and dialogs.
- **Function keys**: every common encoding of F1-F20, Home/End and the arrows is recognised (xterm,
  VT220, rxvt, Linux console). If a terminal or a remote session swallows the function keys, press
  **Esc then a digit**: Esc 1 is F1, ..., Esc 0 is F10.
- **Resizing** the window redraws immediately, also inside the viewer, the editor and dialogs.
- Minimum useful size is about 40x10. When a panel gets narrower than 36 columns (a terminal under
  about 72 columns) the time column is dropped.

## Following mmc's directory in your shell

mmc cannot change the directory of the shell that started it, but `-P` writes its last directory to a
file. Add this to `~/.bashrc` (or `~/.zshrc`) and start mmc as `m`:

```sh
m() { local f; f=$(mktemp) && mmc -P "$f" "$@"; cd "$(cat "$f")"; rm -f "$f"; }
```

## Troubleshooting

**"standard input and output must be a terminal"**: mmc was started with redirected input or output, for
example from a script or `ssh host mmc` without `-t`. Use `ssh -t host mmc`.

**Function keys do nothing / open the wrong thing**: use Esc + digit, or check that your terminal or
multiplexer passes the keys through.

**Lines are drawn as `â”€` or similar garbage**: the terminal is not in UTF-8 but the locale says it is.
Start with `-a`, or fix the terminal's character set.

**Mouse clicks do nothing**: the terminal does not support SGR mouse reporting (mode 1006); old
terminals and some serial consoles do not. Everything is also reachable from the keyboard.

**The screen is garbled after something else wrote to it**: Ctrl-L repaints.

**A file in `/proc` looks empty in the panel**: such files report size 0; the viewer still reads their
contents.
