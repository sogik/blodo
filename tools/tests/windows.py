"""Cross-emit Windows IR and track app imports, including the desktop stubs."""
from fnmatch import fnmatchcase
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
BASELINE = Path(__file__).with_name("windows-imports.txt")
TARGET = "x86_64-pc-windows-msvc"


def app_imports(directory):
    # Blood emits one declaration per *using* shard. Count a symbol only once.
    # Limit the inventory to the app's FFI grants, excluding std and pkg/ui internals.
    package = (ROOT / "app/package.blood").read_text()
    grants = re.search(r"symbols:\s*\[([^]]+)\]", package)
    if not grants:
        raise ValueError("Missing app FFI grants")
    patterns = re.findall(r'"([^"]+)"', grants[1])
    declared = set()
    for path in directory.glob("*.ll"):
        ir = path.read_bytes()
        if f'target triple = "{TARGET}"'.encode() not in ir[:512]:
            raise ValueError(f"Unexpected target in {path}")
        declared.update(re.findall(rb"^declare [^@\n]*@([^ (]+)\(", ir, re.M))
    if not declared:
        raise ValueError(f"No LLVM declarations found in {directory}")
    # Implemented by shell_win.c. Keep the Wayland no-ops visible until replaced.
    return {name for name in map(bytes.decode, declared)
            if name != "blood_ui_post_event" and any(fnmatchcase(name, p) for p in patterns)}


# Entrypoints that must reach the disk, the window and nothing from this platform's desktop.
PORTABLE = ("explorer.browse.main", "explorer.win.main")


def main():
    actual = set()
    with tempfile.TemporaryDirectory() as tmp:
        for entry in ("explorer.main", "explorer.optest.main") + PORTABLE:
            out = Path(tmp) / entry
            subprocess.run(["blood", "build", entry, "--target", "windows-x64",
                            "--emit", "ir", "-o", out], cwd=ROOT, check=True)
            imports = app_imports(out)
            print(f"{entry}: {len(imports)} app imports to port")
            if entry in PORTABLE and imports:
                raise SystemExit(f"{entry} uses platform imports: {sorted(imports)}")
            actual.update(imports)
    expected = set(BASELINE.read_text().split())
    if actual != expected:
        raise SystemExit(f"New app imports: {sorted(actual - expected)}\n"
                         f"Remove obsolete entries from {BASELINE.name}: {sorted(expected - actual)}")


if __name__ == "__main__":
    main()
