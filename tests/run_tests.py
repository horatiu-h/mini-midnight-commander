#!/usr/bin/env python3
"""Drive bin/mmc in a pseudo-terminal, feed it keys and check the screen and the file system.

usage: python3 tests/run_tests.py [path/to/mmc]

The tiny VT emulator below understands exactly what mmc emits: cursor positioning, SGR (ignored),
erase display and the private modes it toggles. Only the Python standard library is used.
"""
import fcntl
import os
import pty
import re
import select
import shutil
import signal
import struct
import sys
import tempfile
import termios
import time

MMC = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "bin/mmc")

KEYS = {
    "up": "\x1b[A", "down": "\x1b[B", "right": "\x1b[C", "left": "\x1b[D",
    "home": "\x1b[H", "end": "\x1b[F", "pgup": "\x1b[5~", "pgdn": "\x1b[6~",
    "ins": "\x1b[2~", "del": "\x1b[3~", "enter": "\r", "tab": "\t", "esc": "\x1b", "bs": "\x7f",
    "f1": "\x1bOP", "f2": "\x1bOQ", "f3": "\x1bOR", "f4": "\x1bOS", "f5": "\x1b[15~",
    "f6": "\x1b[17~", "f7": "\x1b[18~", "f8": "\x1b[19~", "f9": "\x1b[20~", "f10": "\x1b[21~",
    "shift-f6": "\x1b[17;2~", "shift-f4": "\x1b[14;2~",
}


class Screen:
    def __init__(self, rows, cols):
        self.rows, self.cols = rows, cols
        self.grid = [[" "] * cols for _ in range(rows)]
        self.y = self.x = 0
        self.alt = False
        self.buf = b""

    def feed(self, data):
        self.buf += data
        s = self.buf.decode("utf-8", errors="ignore") if self._complete() else None
        if s is None:
            return
        self.buf = b""
        i = 0
        while i < len(s):
            c = s[i]
            if c == "\x1b":
                m = re.match(r"\x1b\[([?0-9;]*)([A-Za-z])", s[i:])
                if not m:
                    i += 1
                    continue
                params, final = m.group(1), m.group(2)
                i += m.end()
                if final == "H":
                    p = [int(v) if v else 1 for v in params.split(";")] if params else [1, 1]
                    self.y, self.x = p[0] - 1, (p[1] - 1 if len(p) > 1 else 0)
                elif final == "J" and params == "2":
                    self.grid = [[" "] * self.cols for _ in range(self.rows)]
                elif final == "h" and params == "?1049":
                    self.alt = True
                elif final == "l" and params == "?1049":
                    self.alt = False
                continue
            if c == "\r":
                self.x = 0
            elif c == "\n":
                self.y = min(self.y + 1, self.rows - 1)
            elif c >= " ":
                if 0 <= self.y < self.rows and 0 <= self.x < self.cols:
                    self.grid[self.y][self.x] = c
                self.x += 1
            i += 1

    def _complete(self):
        # do not split a UTF-8 sequence
        try:
            self.buf.decode("utf-8")
            return True
        except UnicodeDecodeError as e:
            return e.start < len(self.buf) - 3

    def text(self):
        return "\n".join("".join(r) for r in self.grid)

    def line(self, y):
        return "".join(self.grid[y])


class Mmc:
    def __init__(self, args, cwd, rows=30, cols=100, env=None):
        self.screen = Screen(rows, cols)
        pid, fd = pty.fork()
        if pid == 0:
            os.chdir(cwd)
            e = dict(os.environ)
            e.update({"LANG": "C.UTF-8", "TERM": "xterm", "SHELL": "/bin/sh", "HOME": cwd})
            e.pop("MMC_EDITOR", None)
            if env:
                e.update(env)
            os.execve(MMC, [MMC] + args, e)
        self.pid, self.fd = pid, fd
        self.resize(rows, cols)
        self.pump(0.5)

    def resize(self, rows, cols):
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        self.screen.rows, self.screen.cols = rows, cols
        self.screen.grid = [[" "] * cols for _ in range(rows)]
        os.kill(self.pid, signal.SIGWINCH)

    def pump(self, t=0.25):
        end = time.time() + t
        while True:
            left = end - time.time()
            if left <= 0:
                break
            r, _, _ = select.select([self.fd], [], [], left)
            if not r:
                continue
            try:
                d = os.read(self.fd, 65536)
            except OSError:
                break
            if not d:
                break
            self.screen.feed(d)

    def send(self, *keys, t=0.25):
        for k in keys:
            os.write(self.fd, KEYS.get(k, k).encode())
            self.pump(0.08)
        self.pump(t)

    def type(self, s, t=0.25):
        os.write(self.fd, s.encode())
        self.pump(t)

    def wait_exit(self, timeout=3):
        end = time.time() + timeout
        while time.time() < end:
            self.pump(0.1)
            pid, status = os.waitpid(self.pid, os.WNOHANG)
            if pid:
                return status
        os.kill(self.pid, signal.SIGKILL)
        os.waitpid(self.pid, 0)
        return None

    def text(self):
        return self.screen.text()


failures = 0
passed = 0


def check(name, cond, detail=""):
    global failures, passed
    if cond:
        passed += 1
        print(f"  ok   {name}")
    else:
        failures += 1
        print(f"  FAIL {name} {detail}")


def make_tree(root):
    os.makedirs(os.path.join(root, "left/sub/deep"))
    os.makedirs(os.path.join(root, "right"))
    with open(os.path.join(root, "left/alpha.txt"), "w") as f:
        f.write("hello alpha\nsecond line\n" + "".join(f"line {i}\n" for i in range(200)))
    with open(os.path.join(root, "left/beta.bin"), "wb") as f:
        f.write(bytes(range(256)) * 40)
    with open(os.path.join(root, "left/sub/deep/nested.txt"), "w") as f:
        f.write("nested\n")
    with open(os.path.join(root, "left/zeta.txt"), "w") as f:
        f.write("zeta\n")
    with open(os.path.join(root, "left/ünïcødé.txt"), "w") as f:
        f.write("utf8 ✓ 日本語\n")
    os.symlink("alpha.txt", os.path.join(root, "left/link-to-alpha"))
    os.symlink("missing", os.path.join(root, "left/broken-link"))


def select_entry(m, name):
    """move the cursor in the active panel to name using quick search"""
    m.send("\x13")  # Ctrl-S
    m.type(name, 0.3)
    m.send("esc", t=0.2)


def main():
    if not os.path.exists(MMC):
        print(f"missing binary {MMC}")
        sys.exit(2)
    root = tempfile.mkdtemp(prefix="mmc-test-")
    try:
        make_tree(root)
        L, R = os.path.join(root, "left"), os.path.join(root, "right")

        print("startup and drawing")
        m = Mmc([L, R], root)
        t = m.text()
        check("left panel lists files", "alpha.txt" in t and "beta.bin" in t and "/sub" in t, t)
        check("symlink markers", "@link-to-alpha" in t and "!broken-link" in t)
        check("unicode name drawn", "ünïcødé.txt" in t)
        check("function key bar", "1Help" in t.replace(" ", "") and "10Quit" in t.replace(" ", ""))
        check("menu bar", "Left" in m.screen.line(0) and "Options" in m.screen.line(0))
        check("UP--DIR entry", "UP--DIR" in t)

        print("mkdir (F7)")
        m.send("f7")
        m.type("made/inner", 0.2)
        m.send("enter", t=0.4)
        check("mkdir -p created", os.path.isdir(os.path.join(L, "made/inner")))
        check("new dir shown", "/made" in m.text())

        print("copy (F5) single file")
        select_entry(m, "alpha")
        m.send("f5", t=0.3)
        check("copy dialog", "Copy" in m.text() and "alpha.txt" in m.text())
        m.send("enter", t=0.6)
        check("file copied", os.path.isfile(os.path.join(R, "alpha.txt")))
        check("content equal", open(os.path.join(R, "alpha.txt")).read() == open(os.path.join(L, "alpha.txt")).read())
        check("mode preserved", os.stat(os.path.join(R, "alpha.txt")).st_mode == os.stat(os.path.join(L, "alpha.txt")).st_mode)

        print("copy again asks to overwrite")
        m.send("f5", t=0.3)
        m.send("enter", t=0.4)
        check("overwrite dialog", "already exists" in m.text(), m.text())
        m.send("n", t=0.4)

        print("copy directory recursively with marks")
        select_entry(m, "sub")
        m.send("ins")
        select_entry(m, "zeta")
        m.send("ins")
        check("marked count shown", "in 2 files" in m.text(), m.text())
        m.send("f5", t=0.3)
        m.send("enter", t=0.8)
        check("dir copied", os.path.isfile(os.path.join(R, "sub/deep/nested.txt")))
        check("zeta copied", os.path.isfile(os.path.join(R, "zeta.txt")))

        print("move (F6) and rename in place (Shift-F6)")
        select_entry(m, "zeta")
        m.send("f6", t=0.3)
        m.send("\x15")  # Ctrl-U: clear input before the cursor
        m.type("zeta-moved.txt")
        m.send("enter", t=0.4)
        check("renamed via F6", os.path.isfile(os.path.join(L, "zeta-moved.txt")) and not os.path.exists(os.path.join(L, "zeta.txt")))
        select_entry(m, "zeta-moved")
        m.send("shift-f6", t=0.3)
        m.send("\x15")
        m.type("zeta2.txt")
        m.send("enter", t=0.4)
        check("renamed in place", os.path.isfile(os.path.join(L, "zeta2.txt")))

        print("move dir to other panel")
        select_entry(m, "made")
        m.send("f6", t=0.3)
        m.send("enter", t=0.5)
        check("dir moved", os.path.isdir(os.path.join(R, "made/inner")) and not os.path.exists(os.path.join(L, "made")))

        print("delete (F8)")
        select_entry(m, "zeta2")
        m.send("f8", t=0.3)
        check("delete confirm", "Delete" in m.text())
        m.send("enter", t=0.4)
        check("file deleted", not os.path.exists(os.path.join(L, "zeta2.txt")))
        m.send("tab")
        select_entry(m, "sub")
        m.send("f8", t=0.3)
        m.send("enter", t=0.5)
        check("dir deleted recursively", not os.path.exists(os.path.join(R, "sub")))
        m.send("tab")

        print("viewer (F3)")
        select_entry(m, "alpha")
        m.send("f3", t=0.4)
        t = m.text()
        check("viewer shows text", "hello alpha" in t and "second line" in t)
        m.send("f7", t=0.3)
        m.type("line 150")
        m.send("enter", t=0.4)
        check("viewer search", "line 150" in m.text())
        m.send("f4", t=0.3)
        check("hex mode", "00000000" in m.text() or re.search(r"[0-9a-f]{8}  ", m.text()) is not None)
        m.send("q", t=0.3)
        check("back to panels", "1Help" in m.text().replace(" ", ""))
        select_entry(m, "beta")
        m.send("f3", t=0.4)
        check("binary opens as hex", "00 01 02 03" in m.text(), m.text()[:500])
        m.send("f10", t=0.3)

        print("editor (F4)")
        select_entry(m, "alpha")
        m.send("f4", t=0.4)
        check("editor shows text", "hello alpha" in m.text())
        m.type("XY")
        m.send("end")
        m.type("!")
        m.send("down", "home")
        m.send("\x0b")  # Ctrl-K cut "second line"
        m.send("f2", t=0.3)
        m.send("f10", t=0.3)
        content = open(os.path.join(L, "alpha.txt")).read()
        check("edit saved", content.startswith("XYhello alpha!\nline 0\n"), repr(content[:40]))
        check("trailing newline kept", content.endswith("line 199\n"))

        print("editor: new file (Shift-F4), unicode, quit without saving")
        m.send("shift-f4", t=0.3)
        m.type("new.txt")
        m.send("enter", t=0.4)
        m.type("ünï ✓\tend")
        m.send("enter")
        m.type("2nd")
        m.send("f2", t=0.3)
        m.type("more")
        m.send("f10", t=0.3)
        check("save prompt on quit", "modified" in m.text())
        m.send("d", t=0.3)
        check("new file content", open(os.path.join(L, "new.txt"), encoding="utf-8").read() == "ünï ✓\tend\n2nd\n",
              repr(open(os.path.join(L, "new.txt"), encoding="utf-8").read()))

        print("command line")
        m.type("touch cmd-made && echo done")
        m.send("enter", t=0.6)
        check("command output shown", "done" in m.text() and "Press any key" in m.text(), m.text()[-400:])
        m.send("x", t=0.5)
        check("command ran in panel dir", os.path.exists(os.path.join(L, "cmd-made")))
        check("panel reloaded", "cmd-made" in m.text())
        m.type("cd sub/deep")
        m.send("enter", t=0.3)
        check("cd builtin", "nested.txt" in m.text())
        m.type("cd -")
        m.send("enter", t=0.3)
        check("cd -", "alpha.txt" in m.text())

        print("selection by pattern")
        m.send("+", t=0.3)
        m.send("\x15")
        m.type("*.txt")
        m.send("enter", t=0.3)
        check("glob select", "in 3 files" in m.text() or "in 4 files" in m.text(), m.text())
        m.send("*", t=0.2)
        m.send("-", t=0.3)
        m.send("\x15")
        m.type("*")
        m.send("enter", t=0.3)
        check("unselect all", " files " not in m.screen.line(m.screen.rows - 5))

        print("find file")
        m.send("\x1b?", t=0.3)
        m.send("enter", t=0.3)
        m.send("\x15")
        m.type("nested*")
        m.send("enter", t=0.3)
        m.send("enter", t=0.6)
        check("find shows result", "nested.txt" in m.text(), m.text())
        m.send("enter", t=0.4)
        check("find jumps to dir", "deep" in m.screen.line(1) and "nested.txt" in m.text())

        print("menus and help")
        m.send("f9", t=0.3)
        check("pull-down menu", "Sort order" in m.text())
        m.send("right", t=0.2)
        check("file menu", "Make directory" in m.text())
        m.send("esc", t=0.3)
        m.send("f1", t=0.3)
        check("help", "FUNCTION KEYS" in m.text())
        m.send("q", t=0.3)
        m.send("f2", t=0.3)
        check("command list", "Compare directories" in m.text())
        m.send("esc", t=0.3)

        print("mouse")
        # the left panel shows left/sub/deep here (after find); its ".." is on screen row 4 (1-based)
        m.send("\x1b[<0;3;4M\x1b[<0;3;4m", t=0.1)
        m.send("\x1b[<0;3;4M\x1b[<0;3;4m", t=0.4)          # second click: double click
        check("double click on .. goes up", "/deep" in m.text() and "sub" in m.screen.line(1), m.screen.line(1))
        m.send("\x1b[<65;3;6M", "\x1b[<64;3;6M", t=0.2)    # wheel down / up
        m.send("\x1b[<2;3;5M\x1b[<2;3;5m", t=0.3)          # right click marks
        check("right click marks", "in 1 file" in m.text())
        m.send("\x1b[<0;2;30M\x1b[<0;2;30m", t=0.4)        # "1Help" on the key bar (last row)
        check("key bar click opens help", "FUNCTION KEYS" in m.text())
        m.send("q", t=0.3)

        print("resize")
        m.resize(40, 140)
        m.pump(0.5)
        check("redraw after resize", "10Quit" in m.screen.line(39).replace(" ", ""), m.screen.line(39))
        m.resize(24, 80)
        m.pump(0.5)
        check("small redraw", "Quit" in m.screen.line(23))

        print("quit")
        m.send("f10", t=0.3)
        m.send("enter", t=0.2)
        status = m.wait_exit()
        check("exit status 0", status == 0, str(status))
        check("left alternate screen", not m.screen.alt)

        print("-P writes last directory")
        out = os.path.join(root, "lastdir")
        m = Mmc(["-P", out, L], root)
        m.type("cd sub")
        m.send("enter", t=0.3)
        m.send("f10", t=0.3)
        m.send("y", t=0.2)
        m.wait_exit()
        check("-P file", os.path.exists(out) and open(out).read().strip() == os.path.join(L, "sub"))

        print("ascii mode and black & white")
        m = Mmc(["-a", "-b", L], root)
        t = m.text()
        check("ascii box", "+" in t and "|" in t and "═" not in t)
        m.send("\x1b0", t=0.3)  # Esc 0 = F10
        m.send("y", t=0.2)
        check("Esc-digit as F-key", m.wait_exit() == 0)
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"\n{passed} passed, {failures} failed")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
