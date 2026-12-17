# mmc key reference

Every key mmc understands, by context. `C-` is Ctrl, `M-` is Alt (or Esc followed by the key), `S-` is
Shift. On terminals without function keys, **Esc then a digit** works as F1-F10 (Esc 0 = F10).
Explanations are in the [user guide](USER-GUIDE.md).

## Panels

| Key | Action |
|---|---|
| Up, C-p / Down, C-n | previous / next entry |
| PgUp / PgDn | one page |
| Home, M-< / End, M-> | first / last entry (Home/End edit the command line when it has text) |
| Enter | open: directory, executable (runs it), other file (views it); runs the command line if not empty |
| Left / Right | parent directory / enter directory (brief mode: previous / next column); command line when not empty |
| Backspace | parent directory (command line when not empty) |
| C-PgUp / C-PgDn | parent directory / enter directory |
| Tab | switch panel |
| Insert, C-t | mark / unmark and move down |
| `+` / `-` / `*` | select by pattern / unselect by pattern / invert (command line empty) |
| C-s, M-s | quick search |
| C-Space | directory size |
| C-r | reload |
| C-u | swap panels (command line empty) |
| C-l | repaint the screen |
| M-t | cycle listing mode: full, brief, long |
| M-. | show / hide dot files |
| M-i | other panel: same directory |
| M-o | other panel: directory under the cursor |
| M-h | directory history |
| M-c | quick cd |
| M-? | find file |

## Function keys

| Key | Action |
|---|---|
| F1 | help |
| F2 | command list |
| F3 | view |
| F4 | edit (`$MMC_EDITOR` if set) |
| F5 | copy |
| F6 | move / rename |
| F7 | make directory |
| F8, Delete | delete (Delete only when the command line is empty) |
| F9 | pull-down menu |
| F10 | quit |
| S-F4 | new file |
| S-F5 | copy |
| S-F6 | rename in place |

## Ctrl-X prefix

| Keys | Action |
|---|---|
| C-x d | compare directories |
| C-x c | chmod |
| C-x o | chown |
| C-x s | symlink |
| C-x p | put the current entry's full path on the command line |
| C-x t | put the marked names (or the current one) on the command line |

## Command line

| Key | Action |
|---|---|
| any text, Enter | run in the active panel's directory with `/bin/sh -c` |
| M-Enter | insert the current name |
| M-p / M-n | previous / next command |
| M-H (Alt-Shift-h) | command history list |
| C-o | interactive shell (`exit` to return) |
| Esc, C-c, C-g | clear |
| editing keys | as in input fields, below |

Built-in commands: `cd [dir]`, `cd -`, `exit`.

## Input fields and the command line

| Key | Action |
|---|---|
| Left, C-b / Right, C-f | one character |
| Home, C-a / End, C-e | start / end |
| C-Left, M-b / C-Right, M-f | one word |
| Backspace / Delete, C-d | delete a character |
| C-w, M-Backspace | delete the previous word |
| C-k / C-u | delete to the end / to the start |
| Enter / Esc | accept / cancel |

## Dialogs and lists

| Key | Action |
|---|---|
| Left, Right, Tab, S-Tab | choose a button |
| Enter, Space | press the selected button |
| hot letter | press that button |
| Up/Down, C-p/C-n, PgUp/PgDn, Home/End | move in a list |
| typing | jump to the first list item containing the text |
| Esc, F10, C-c, C-g | cancel |

## Pull-down menus (F9)

| Key | Action |
|---|---|
| Left / Right | previous / next menu |
| Up / Down, Home / End | choose an item |
| Enter, first letter | run the item |
| Esc, F9, F10 | close |

## Viewer (F3)

| Key | Action |
|---|---|
| Up, k, C-p / Down, j, C-n, Enter | one line |
| PgUp, b, M-v / PgDn, Space, C-v | one page |
| Home, g, C-Home / End, G, C-End | start / end |
| Left, h / Right, l | scroll sideways (unwrapped text) |
| F2, w | wrap on / off |
| F4 | hex / text |
| F5 | go to line, `0x` offset or `N%` |
| F7, / | search |
| n, S-F7 | next match |
| F1 | help |
| q, Esc, F3, F10, C-c | quit |

## Editor (F4)

| Key | Action |
|---|---|
| arrows, PgUp, PgDn | move |
| Home, C-a | first non-blank, then column 1 |
| End, C-e | end of line |
| C-Home / C-End | start / end of file |
| C-Left / C-Right | previous / next word |
| Enter, Tab, Backspace, Delete, C-d | edit |
| F2, C-s | save |
| F7, C-f | search |
| S-F7, C-n | find next |
| F4, C-r | replace |
| F8, C-y | delete line |
| C-k | cut line (repeat to collect several) |
| C-u | paste cut lines |
| C-g, M-l | go to line |
| F1 | help |
| F10, Esc, C-q | quit (asks to save changes) |

## Mouse

| Action | Effect |
|---|---|
| left click | select entry / button / menu / key-bar key; places the editor cursor |
| double click | open entry |
| right click | mark / unmark entry |
| wheel | scroll |
| Shift + drag | terminal's own text selection (in most terminals) |
