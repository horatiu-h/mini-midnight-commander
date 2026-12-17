# Changelog

## v1.0.0 - 2026-12-18

First release.

- Two panels with full, brief and long listings; sorting by name, extension, size, time (reversible);
  directories first; hidden files toggle; per-panel filter; directory history; quick cd; quick search.
- Copy, move/rename, delete, mkdir (with parents), rename in place, chmod, chown, symlink. Recursive copy
  keeps modes, times, symlinks, FIFOs and (as root) owners and device nodes; move falls back to copy +
  delete across file systems; progress with abort; overwrite and error dialogs.
- Marking with Insert/Ctrl-T, select/unselect by pattern, invert, right click.
- Memory-mapped viewer with text (wrap/unwrap) and hex modes, search, go to line/offset/percentage.
- UTF-8 editor with search, replace, line cut/paste, go to line; keeps final newline and CRLF.
  `MMC_EDITOR` selects an external editor.
- Command line running in the active panel's directory, built-in `cd`, history, Ctrl-O shell.
- Find file by name pattern and content; compare directories; directory sizes.
- Pull-down menus, command list, mouse support, live resize, ASCII and black-and-white modes,
  Esc+digit as F-keys, `-P` to hand the last directory to the shell.
- Static binaries for x86-64 and ARM64 (~190 KB, musl), no runtime dependencies. The ARM64 binary
  was added to the v1.0.0 release afterwards, built by CI from the same tag.
