"""Exercise client decorations with a real mouse on a private Weston desktop (#84)."""
import os
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from pathlib import Path

from PIL import Image, ImageChops, ImageGrab


@contextmanager
def process(args, **kw):
    p = subprocess.Popen(args, **kw)
    try:
        yield p
    finally:
        if p.poll() is None:
            p.terminate()
            p.wait(timeout=5)


def until(check):
    end = time.monotonic() + 20
    while time.monotonic() < end:
        if check():
            return
        time.sleep(0.1)
    raise AssertionError(f"Timed out waiting for {check.__name__}")


def test(root, app):
    # No panel, clock, wallpaper animation or other clients in the screenshot.
    config = root / "weston.ini"
    Image.new("RGB", (4, 4), (64, 80, 96)).save(root / "tile.png")
    config.write_text(f"[shell]\npanel-position=none\nbackground-image={root}/tile.png\n"
                      "background-color=0xff405060\nlocking=false\n")
    read, write = os.pipe()
    with process(["Xvfb", "-displayfd", str(write), "-screen", "0", "1600x1000x24",
                  "-nolisten", "tcp", "-extension", "MIT-SHM"], pass_fds=(write,)):
        os.close(write)
        with os.fdopen(read) as fd:
            display = ":" + fd.readline().strip()
        env = dict(os.environ, HOME=str(root), XDG_RUNTIME_DIR=str(root), DISPLAY=display,
                   LIBGL_ALWAYS_SOFTWARE="1", LP_NUM_THREADS="2")
        for key in ("WAYLAND_DISPLAY", "WAYLAND_SOCKET", "DBUS_SESSION_BUS_ADDRESS",
                    "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"):
            env.pop(key, None)
        with process(["weston", "--backend=x11-backend.so", "--socket=wayland-test",
                      "--width=1600", "--height=1000", "--idle-time=0", f"--config={config}"], env=env):
            def shot():
                return ImageGrab.grab(xdisplay=display)

            def mouse(*args):
                subprocess.run(["xdotool", *map(str, args)], env=env, check=True, timeout=5)

            until(lambda: shot().getpixel((500, 500)) == (64, 80, 96))
            # Weston can draw the pointer in software. Use the plain desktop
            # colour and ignore any small isolated changes outside the window.
            background = Image.new("RGB", (1600, 1000), (64, 80, 96))

            def bounds():
                diff = ImageChops.difference(background, shot())
                # Only scan rows/columns through the centre, away from the mouse.
                row = diff.crop((0, 500, 1600, 501)).getbbox()
                col = diff.crop((800, 0, 801, 1000)).getbbox()
                if row and col and row[2] - row[0] > 400 and col[3] - col[1] > 300:
                    return row[0], col[1], row[2], col[3]

            client = dict(env, WAYLAND_DISPLAY="wayland-test")
            client.pop("DISPLAY")
            with process([app, str(root)], env=client) as p:
                until(bounds)
                time.sleep(1)
                left, top, right, bottom = bounds()
                # Drag towards the centre so both ends stay on the desktop.
                dx = 40 if left < 150 else -40
                x, y = left + 240, top + 18
                mouse("mousemove", x, y, "sleep", .2, "mousedown", 1, "sleep", .6,
                      "mousemove", x + dx, y, "sleep", .2, "mouseup", 1)
                left, right = left + dx, right + dx

                def at_expected_bounds():
                    return bounds() == (left, top, right, bottom)

                until(at_expected_bounds)
                mouse("mousemove", right + 2, bottom + 2, "sleep", .2, "mousedown", 1,
                      "sleep", .5, "mousemove", right - 58, bottom - 58, "sleep", .3, "mouseup", 1)
                right, bottom = right - 60, bottom - 60
                until(at_expected_bounds)
                mouse("mousemove", right - 60, y, "sleep", .2, "click", 1)
                until(lambda: bounds() == (0, 0, 1600, 1000))
                mouse("mousemove", 1540, 18, "sleep", .2, "click", 1)
                until(at_expected_bounds)
                # Releasing outside the close button must cancel the click.
                mouse("mousemove", right - 20, y, "sleep", .2, "mousedown", 1,
                      "mousemove", right - 140, y, "mouseup", 1, "sleep", .4)
                assert p.poll() is None and at_expected_bounds()
                mouse("mousemove", right - 100, y, "sleep", .2, "click", 1)
                until(lambda: bounds() is None)
                mouse("key", "super+Tab")
                until(at_expected_bounds)
                mouse("mousemove", right - 20, y, "sleep", .2, "click", 1)
                assert p.wait(timeout=5) == 0


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        test(Path(tmp), str(Path(sys.argv[1] if len(sys.argv) > 1 else "./blodo").resolve()))
    print("Window frame OK")
