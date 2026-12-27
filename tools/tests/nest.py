"""A private KWin with no screen, a pretend mouse and keyboard, and screenshots of it.
Run inside `dbus-run-session`, so nothing reaches the real desktop."""
import os, socket, struct, subprocess, sys, time
from gi.repository import Gio, GLib
from PIL import Image

SOCK = os.environ.get("NEST_SOCK", "wl-explorer-test")
RUN = os.environ["XDG_RUNTIME_DIR"]


class Pretend:
    """Speaks just enough Wayland for org_kde_kwin_fake_input."""

    def __init__(self, name=SOCK):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(f"{RUN}/{name}")
        self.buf = b""
        self.send(1, 1, struct.pack("<I", 2))
        self.send(1, 0, struct.pack("<I", 3))
        self.globals = {}
        done = False
        while not done:
            for obj, op, body in self.events():
                if obj == 2 and op == 0:
                    n, size = struct.unpack_from("<II", body)
                    iface = body[8:8 + size - 1].decode()
                    ver = struct.unpack_from("<I", body, 8 + (size + 3) // 4 * 4)[0]
                    self.globals[iface] = (n, ver)
                if obj == 3:
                    done = True
        n, ver = self.globals["org_kde_kwin_fake_input"]
        name = b"org_kde_kwin_fake_input\0"
        self.fake = 4
        self.send(2, 0, struct.pack("<II", n, len(name)) + name.ljust((len(name) + 3) // 4 * 4, b"\0") + struct.pack("<II", min(ver, 5), self.fake))
        self.send(self.fake, 0, self.text("test") + self.text("test"))
        time.sleep(0.1)

    @staticmethod
    def text(t):
        b = t.encode() + b"\0"
        return struct.pack("<I", len(b)) + b.ljust((len(b) + 3) // 4 * 4, b"\0")

    def send(self, obj, op, body=b""):
        self.s.sendall(struct.pack("<II", obj, ((8 + len(body)) << 16) | op) + body)

    def events(self):
        self.buf += self.s.recv(65536)
        out = []
        while len(self.buf) >= 8:
            obj, head = struct.unpack_from("<II", self.buf)
            size = head >> 16
            if len(self.buf) < size:
                break
            out.append((obj, head & 0xFFFF, self.buf[8:size]))
            self.buf = self.buf[size:]
        return out

    def fix(self, v):
        return struct.pack("<i", int(round(v * 256)))

    def move(self, x, y):
        self.send(self.fake, 9, self.fix(x) + self.fix(y))

    def button(self, code, down):
        self.send(self.fake, 2, struct.pack("<II", code, 1 if down else 0))

    def click(self, x, y, code=0x110, times=1):
        self.move(x, y)
        time.sleep(0.02)
        for _ in range(times):
            self.button(code, True)
            time.sleep(0.02)
            self.button(code, False)
            time.sleep(0.03)

    def wheel(self, v):
        self.send(self.fake, 3, struct.pack("<I", 0) + self.fix(v))

    def key(self, code, mods=()):
        for m in mods:
            self.send(self.fake, 10, struct.pack("<II", m, 1))
        self.send(self.fake, 10, struct.pack("<II", code, 1))
        time.sleep(0.01)
        self.send(self.fake, 10, struct.pack("<II", code, 0))
        for m in reversed(mods):
            self.send(self.fake, 10, struct.pack("<II", m, 0))
        time.sleep(0.01)

    KEYS = {c: i for i, c in {
        **{16 + i: c for i, c in enumerate("qwertyuiop")}, **{30 + i: c for i, c in enumerate("asdfghjkl")},
        **{44 + i: c for i, c in enumerate("zxcvbnm")}, 51: ",", **{2 + i: c for i, c in enumerate("1234567890")},
        57: " ", 52: ".", 53: "/", 12: "-"}.items()}

    def write(self, text):
        for c in text:
            if c == "~":
                self.key(41, (42,))
            elif c.isupper():
                self.key(self.KEYS[c.lower()], (42,))
            else:
                self.key(self.KEYS[c])


CTRL, SHIFT, ALT = 29, 42, 56
ENTER, ESC, BACK, TAB = 28, 1, 14, 15
UP, DOWN, LEFT, RIGHT, HOME, END, PGUP, PGDN, DEL = 103, 108, 105, 106, 102, 107, 104, 109, 111


def shot(path):
    bus = Gio.bus_get_sync(Gio.BusType.SESSION)
    r, w = os.pipe()
    fds = Gio.UnixFDList.new()
    h = fds.append(w)
    os.close(w)
    data = []
    import threading

    def drain():
        while True:
            b = os.read(r, 1 << 20)
            if not b:
                return
            data.append(b)
    t = threading.Thread(target=drain)
    t.start()
    res, _ = bus.call_with_unix_fd_list_sync(
        "org.kde.KWin", "/org/kde/KWin/ScreenShot2", "org.kde.KWin.ScreenShot2", "CaptureWorkspace",
        GLib.Variant("(a{sv}h)", ({"native-resolution": GLib.Variant("b", True)}, h)), None, 0, 10000, fds)
    del fds
    t.join(5)
    info = res.unpack()[0]
    raw = b"".join(data)
    im = Image.frombuffer("RGBA", (info["width"], info["height"]), raw, "raw", "BGRA" if info["format"] in (4, 5, 6) else "RGBA", info["stride"], 1).convert("RGB")
    im.save(path)
    return im


def kwin(width=1280, height=860, extra=(), scale=1):
    env = dict(os.environ, KWIN_WAYLAND_NO_PERMISSION_CHECKS="1", KWIN_SCREENSHOT_NO_PERMISSION_CHECKS="1",
               XDG_CONFIG_HOME=os.environ["NEST"] + "/config", XDG_CACHE_HOME=os.environ["NEST"] + "/cache",
               XKB_DEFAULT_LAYOUT="us")
    env.pop("WAYLAND_DISPLAY", None)
    env.pop("DISPLAY", None)
    # It remembers the scale that its screen had the last time.
    screen = os.environ["NEST"] + "/config/kwinoutputconfig.json"
    if os.path.exists(screen): os.unlink(screen)
    log = open(os.environ["NEST"] + "/kwin.log", "w")
    p = subprocess.Popen(["kwin_wayland", "--virtual", "--width", str(int(width * scale)), "--height", str(int(height * scale)), "--socket", SOCK,
                          "--no-lockscreen", "--no-global-shortcuts", *extra], env=env, stdout=log, stderr=log)
    for _ in range(100):
        if os.path.exists(f"{RUN}/{SOCK}"):
            break
        time.sleep(0.05)
    time.sleep(0.6)
    if scale != 1:
        subprocess.run(["kscreen-doctor", f"output.Virtual-0.scale.{scale}"], env=dict(env, WAYLAND_DISPLAY=SOCK, KSCREEN_BACKEND_INPROCESS="1", QT_QPA_PLATFORM="wayland"), timeout=8)
    return p


def app(prog, args=(), home="/dev/shm/demo-explorer", log="app.log", **more):
    env = dict(os.environ, WAYLAND_DISPLAY=SOCK, HOME=home, EXPLORER_TRACE="1", **more)
    # Neither the user's trash nor their settings.
    for name in ("DISPLAY", "XDG_DATA_HOME", "XDG_CONFIG_HOME"): env.pop(name, None)
    out = open(os.environ["NEST"] + "/" + log, "w")
    return subprocess.Popen([prog, *args], env=env, stdout=out, stderr=out)


class Clipboard(Pretend):
    """Reads the clipboard without having the focus, as clipboard managers do."""

    def __init__(self):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(f"{RUN}/{SOCK}")
        self.buf = b""
        self.send(1, 1, struct.pack("<I", 2))
        self.send(1, 0, struct.pack("<I", 3))
        self.globals = {}
        done = False
        while not done:
            for obj, op, body in self.events():
                if obj == 2 and op == 0:
                    n, size = struct.unpack_from("<II", body)
                    self.globals[body[8:8 + size - 1].decode()] = (n, struct.unpack_from("<I", body, 8 + (size + 3) // 4 * 4)[0])
                if obj == 3:
                    done = True
        self.which = "ext_data_control_manager_v1" if "ext_data_control_manager_v1" in self.globals else "zwlr_data_control_manager_v1"
        self.bind(self.which, 4)
        self.bind("wl_seat", 5)
        # get_data_device(id, seat) is request 1 of the manager.
        self.send(4, 1, struct.pack("<II", 6, 5))

    def bind(self, name, new):
        n, _ = self.globals[name]
        b = name.encode() + b"\0"
        self.send(2, 0, struct.pack("<II", n, len(b)) + b.ljust((len(b) + 3) // 4 * 4, b"\0") + struct.pack("<II", 1, new))

    def look(self, wait=0.4):
        """{mime: text} of what is on the clipboard now."""
        offers, chosen = {}, None
        self.s.settimeout(wait)
        try:
            while True:
                for obj, op, body in self.events():
                    if obj == 6 and op == 0:
                        offers[struct.unpack("<I", body)[0]] = []
                    elif obj in offers and op == 0:
                        size = struct.unpack_from("<I", body)[0]
                        offers[obj].append(body[4:4 + size - 1].decode())
                    elif obj == 6 and op == 1:
                        chosen = struct.unpack("<I", body)[0]
        except (TimeoutError, socket.timeout):
            pass
        out = {}
        for mime in offers.get(chosen, []):
            r, w = os.pipe()
            b = mime.encode() + b"\0"
            body = struct.pack("<I", len(b)) + b.ljust((len(b) + 3) // 4 * 4, b"\0")
            msg = struct.pack("<II", chosen, ((8 + len(body)) << 16) | 0) + body
            socket.send_fds(self.s, [msg], [w])
            os.close(w)
            data = b""
            import select
            while select.select([r], [], [], 1.0)[0]:
                part = os.read(r, 65536)
                if not part:
                    break
                data += part
            os.close(r)
            out[mime] = data[:400]
        return out
