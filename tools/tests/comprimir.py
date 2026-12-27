"""Makes one archive of each kind with OPTEST, takes it apart with other programs and compares.

    comprimir.py OPTEST FOLDER [NAME...]     FOLDER is one whose entries NAME... go in (default: all)
"""
import os, shutil, subprocess, sys, tempfile, zipfile, stat

prog, base = sys.argv[1], os.path.abspath(sys.argv[2])
names = sys.argv[3:] or sorted(os.listdir(base))
work = tempfile.mkdtemp(prefix="prueba-comprimir-", dir="/dev/shm")

def tree(top, names):
    out = {}
    def add(p, rel):
        st = os.lstat(p)
        kind = stat.S_IFMT(st.st_mode)
        what = os.readlink(p) if stat.S_ISLNK(st.st_mode) else open(p, "rb").read() if stat.S_ISREG(st.st_mode) else b""
        out[os.fsencode(rel)] = (kind, 0 if stat.S_ISLNK(st.st_mode) else stat.S_IMODE(st.st_mode), what, None if stat.S_ISLNK(st.st_mode) else int(st.st_mtime))
        if stat.S_ISDIR(st.st_mode):
            for n in os.listdir(p): add(os.path.join(p, n), os.path.join(rel, n))
    for n in names: add(os.path.join(top, n), n)
    return out

want = tree(base, names)
bad = 0
def compare(label, got, times=True, modes=True):
    global bad
    wrong = []
    for k in sorted(set(want) | set(got)):
        a, b = want.get(k), got.get(k)
        if a is None or b is None: wrong.append((k, "falta" if b is None else "sobra")); continue
        if a[0] != b[0] or a[2] != b[2]: wrong.append((k, "distinto")); continue
        if modes and a[1] != b[1]: wrong.append((k, f"permisos {a[1]:o} {b[1]:o}"))
        if times and a[3] != b[3]: wrong.append((k, f"fecha {a[3]} {b[3]}"))
    # `unzip` drops the bytes of a name that are not UTF-8, and `7z` refuses links to elsewhere.
    if label == "unzip": wrong = [w for w in wrong if b"\xff" not in w[0] and b"raro" not in w[0]]
    if label == "7z": wrong = [w for w in wrong if not (want.get(w[0]) and stat.S_ISLNK(want[w[0]][0]))]
    print(f"  {label}: " + ("igual" if not wrong else f"MAL {len(wrong)}: {wrong[:4]}"))
    bad += len(wrong)

try:
    for end, tools in [
        ("zip", [["unzip", "-qq"], ["bsdtar", "-xpf"], ["7z", "x", "-y", "-bso0", "-snld"]]),
        ("tar", [["tar", "-xpf"], ["bsdtar", "-xpf"]]),
        ("tar.gz", [["tar", "-xpzf"]]),
        ("tar.zst", [["tar", "--zstd", "-xpf"], ["bsdtar", "-xpf"]]),
        ("tar.xz", [["tar", "-xpJf"]]),
    ]:
        name = f"zz-prueba.{end}"
        r = subprocess.run([prog, "/dev/shm/no-existe", "pack", "-", base, name] + names, capture_output=True, text=True)
        print(r.stderr.strip())
        made = os.path.join(base, name)
        if not r.stderr.startswith("bien") or not os.path.exists(made): bad += 1; continue
        for t in tools:
            d = tempfile.mkdtemp(dir=work)
            q = subprocess.run(t + [made], cwd=d, capture_output=True)
            if q.returncode: print("   ", t[0], "dice", q.returncode, (q.stderr or q.stdout)[-300:]); bad += 1
            compare(t[0], tree(d, os.listdir(d)), modes=True)
            subprocess.run(["chmod", "-R", "u+rwx", d]); shutil.rmtree(d)
        if end == "zip":
            z = zipfile.ZipFile(made)
            print("  python:", "bien" if z.testzip() is None else "MAL", len(z.infolist()), "entradas")
        os.unlink(made)
finally:
    shutil.rmtree(work, ignore_errors=True)
left = [n for n in os.listdir(base) if n.endswith(".parte")]
if left: print("se queda", left); bad += 1
print("TODO BIEN" if not bad else f"{bad} FALLOS")
sys.exit(bool(bad))
