"""The limits of taking archives apart, one case at a time.

    limites_extraer.py OPTEST CASE...     grande muchos memoria mayusculas rar disco
"""
import os, shutil, struct, subprocess, sys, time, zipfile, zlib

prog, cases = os.path.abspath(sys.argv[1]), sys.argv[2:]
bad = 0

def check(what, ok, more=""):
    global bad
    print("  ", "bien" if ok else "MAL ", what, "" if ok else more, flush=True)
    bad += not ok

def box(where, name):
    d = f"{where}/prueba-limite-{name}"
    shutil.rmtree(d, ignore_errors=True); os.makedirs(d); return d

def unpack(ark):
    """Says how it went, how long it took and the most memory it had."""
    t = time.time(); child = subprocess.Popen([prog, "/dev/shm/no", "unpack", "-", "-", ark], stderr=subprocess.PIPE, text=True, errors="replace")
    said = child.stderr.read(); _, code, use = os.wait4(child.pid, 0)
    return said.strip() if not code else f"SE HA CAÍDO {said[:300]}", (time.time() - t) * 1000, use.ru_maxrss / 1024

def grande():
    d = box("/var/tmp", "grande"); n = 4_500_000_000
    try:
        # Zeros, with something at each end to know that it is all there.
        with open(d + "/g.bin", "wb") as f: f.write(b"principio"); f.truncate(n); f.seek(n - 3); f.write(b"fin")
        subprocess.run(["7z", "a", "-tzip", "-mx1", "-bso0", "-bsp0", "z.zip", "g.bin"], cwd=d, check=True)
        subprocess.run("zstd -q -1 -T0 -o g2.bin.zst g.bin", shell=True, cwd=d, check=True)
        os.unlink(d + "/g.bin")
        for ark, out in (("z.zip", "g.bin"), ("g2.bin.zst", "g2.bin")):
            said, ms, mb = unpack(f"{d}/{ark}")
            print(f"{ark}: {said}  {ms:.0f} ms, {mb:.0f} MB")
            with open(f"{d}/{out}", "rb") as f:
                a = f.read(9); f.seek(n - 3); b = f.read()
            check("entero", os.path.getsize(f"{d}/{out}") == n and (a, b) == (b"principio", b"fin"), (a, b))
            os.unlink(f"{d}/{out}")
    finally: shutil.rmtree(d)

def muchos():
    d = box("/dev/shm", "muchos"); n = 70_000
    try:
        with zipfile.ZipFile(d + "/m.zip", "w", 0) as f:
            for i in range(n): f.writestr(f"m/{i // 1000:02}/{i:05}.txt", str(i))
        subprocess.run(["bsdtar", "-cf", "m.tar", "@m.zip"], cwd=d, check=True)
        subprocess.run(["bsdtar", "-cJf", "m.tar.xz", "@m.zip"], cwd=d, check=True)
        for ark in ("m.zip", "m.tar", "m.tar.xz"):
            said, ms, mb = unpack(f"{d}/{ark}")
            print(f"{ark}: {said}  {ms:.0f} ms, {mb:.0f} MB")
            got = {f: open(os.path.join(h, f)).read() for h, _, fs in os.walk(d + "/m") for f in fs}
            check("todos y cada uno lo suyo", len(got) == n and all(int(k[:5]) == int(v) for k, v in got.items()), len(got))
            shutil.rmtree(d + "/m")
    finally: shutil.rmtree(d)

def memoria():
    d = box("/dev/shm", "memoria")
    try:
        os.symlink("/dev/shm/prueba-inc/include", d + "/include")
        for end in ("zip", "tar", "tar.gz", "tar.zst", "tar.xz", "7z"):
            ark = f"{d}/i.{end}"
            if end in ("7z",): subprocess.run(["7z", "a", "-mx1", "-bso0", "-bsp0", ark, "/dev/shm/prueba-med/include"], check=True)
            elif end == "tar.xz": subprocess.run(["tar", "-C", "/dev/shm/prueba-med", "-I", "xz -1 -T0", "-cf", ark, "include"], check=True)
            else:
                r = subprocess.run([prog, "/dev/shm/no", "pack", "-", "/dev/shm/prueba-inc", f"i.{end}", "include"], capture_output=True, text=True); os.rename(f"/dev/shm/prueba-inc/i.{end}", ark)
            os.path.islink(d + "/include") and os.unlink(d + "/include")
            said, ms, mb = unpack(ark); print(f"{end:8} {said.split('[')[0]} {ms:.0f} ms, {mb:.0f} MB de memoria")
            check("menos de 300 MB", mb < 300, mb); shutil.rmtree(d + "/include"); os.unlink(ark)
    finally: shutil.rmtree(d)

def mayusculas():
    # A disk that takes A.txt and a.txt for the same, as those of Windows and phones.
    d = box("/dev/shm", "mayus")
    try:
        with zipfile.ZipFile(d + "/c.zip", "w") as f:
            for n, t in (("c/A.txt", "grande"), ("c/a.txt", "chica"), ("c/Fotos/1", "1"), ("c/fotos/2", "2"), ("c/fotos/1", "otro 1")): f.writestr(n, t)
        subprocess.run(["bsdtar", "-cf", "c.tar", "@c.zip"], cwd=d, check=True)
        r = subprocess.run(["unshare", "-rm", "sh", "-c", f"mkdir {d}/m && mount -t tmpfs -o casefold none {d}/m && mkdir {d}/m/x && chattr +F {d}/m/x && cd {d}/m/x && touch P && ls p >/dev/null && rm P && for e in zip tar; do cp {d}/c.$e . && {prog} /dev/shm/no unpack - - {d}/m/x/c.$e; echo == $e; (find c -type f | sort | while read f; do echo \"$f=$(cat \"$f\")\"; done); rm -r c c.$e; done; ls -A"], capture_output=True, text=True)
        print(r.stderr.strip()); print(r.stdout.strip())
        for part in r.stdout.split("== ")[1:]: check("no se pierde ninguno", sorted(l.split("=")[1] for l in part.splitlines() if "=" in l) == ["1", "2", "chica", "grande", "otro 1"], part)
        check("probado", r.stdout.count("== ") == 2, r.stdout)
    finally: shutil.rmtree(d)

def vint(n):
    out = b""
    while True:
        out += bytes([n & 127 | (128 if n > 127 else 0)]); n >>= 7
        if not n: return out

def rar_block(body, data=b""):
    b = vint(len(body)) + body
    return struct.pack("<I", zlib.crc32(b)) + b + data

def rar(files):
    """A RAR 5 with everything as it is, since the program that makes them is not free."""
    out = b"Rar!\x1a\x07\x01\x00" + rar_block(vint(1) + vint(0) + vint(0))
    for name, data in files:
        n = name.encode()
        out += rar_block(vint(2) + vint(2) + vint(len(data)) + vint(6) + vint(len(data)) + vint(0o100644) + struct.pack("<I", 1_600_000_000) + struct.pack("<I", zlib.crc32(data)) + vint(0) + vint(1) + vint(len(n)) + n, data)
    return out + rar_block(vint(5) + vint(0) + vint(0))

def rar_case():
    d = box("/dev/shm", "rar")
    try:
        files = [("fotos/playa.jpg", os.urandom(300_000)), ("fotos/año/mar.txt", b"hola")]
        open(d + "/viaje.rar", "wb").write(rar(files))
        for path in (os.environ["PATH"], "solo-bsdtar"):
            env = dict(os.environ)
            if path == "solo-bsdtar":
                os.mkdir(d + "/bin"); os.symlink(shutil.which("bsdtar"), d + "/bin/bsdtar"); env["PATH"] = d + "/bin"
            r = subprocess.run([prog, "/dev/shm/no", "unpack", "-", "-", d + "/viaje.rar"], capture_output=True, text=True, env=env); print(r.stderr.strip())
            check("con bsdtar" if path == "solo-bsdtar" else "con 7z", all(os.path.exists(f"{d}/{n}") and open(f"{d}/{n}", "rb").read() == t for n, t in files) and int(os.stat(d + "/fotos/playa.jpg").st_mtime) == 1_600_000_000, os.listdir(d))
            shutil.rmtree(d + "/fotos", ignore_errors=True)
        shutil.rmtree(d + "/bin"); os.mkdir(d + "/bin")
        r = subprocess.run([prog, "/dev/shm/no", "unpack", "-", "-", d + "/viaje.rar"], capture_output=True, text=True, env={**os.environ, "PATH": d + "/bin"}); print(r.stderr.strip())
        check("sin ninguno dice cuál falta", "falta el programa" in r.stderr and sorted(os.listdir(d)) == ["bin", "viaje.rar"], os.listdir(d))
        # Several parts with one name: the first one brings the rest.
        subprocess.run(["7z", "a", "-v100k", "-bso0", "-bsp0", "p.7z", "viaje.rar"], cwd=d, check=True)
        r = subprocess.run([prog, "/dev/shm/no", "unpack", "-", "-", d + "/p.7z.001"], capture_output=True, text=True); print(r.stderr.strip())
        check("en varias partes", "bien" in r.stderr and any(n.startswith("viaje (2)") for n in os.listdir(d)), os.listdir(d))
    finally: shutil.rmtree(d)

def disco():
    # The disk with the project turns, and is NTFS.
    d = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../.prueba-disco") + "/limite"; shutil.rmtree(d, ignore_errors=True); os.makedirs(d)
    try:
        for end in ("zip", "tar.gz"):
            subprocess.run([prog, "/dev/shm/no", "pack", "-", "/dev/shm/prueba-med", f"i.{end}", "include"], capture_output=True); shutil.move(f"/dev/shm/prueba-med/i.{end}", f"{d}/i.{end}")
            said, ms, mb = unpack(f"{d}/i.{end}"); print(f"{end}: {said}  {ms:.0f} ms, {mb:.0f} MB")
            r = subprocess.run(["diff", "-rq", "--no-dereference", "/dev/shm/prueba-med/include", d + "/include"], capture_output=True, text=True); check("igual que el original", r.returncode == 0, r.stdout[:300] + r.stderr[:300])
            shutil.rmtree(d + "/include")
    finally: shutil.rmtree(d)

for c in cases:
    print("---", c, flush=True); {"rar": rar_case}.get(c, globals().get(c))()
print("TODO BIEN" if not bad else f"{bad} FALLOS")
sys.exit(bool(bad))
