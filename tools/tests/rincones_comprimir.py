"""The odd corners of making an archive: huge, very many, shut, taken, changing and full.

    rincones_comprimir.py OPTEST CASE...

Cases: grande muchos cerrados nombre cambia lleno memoria giro lejos. `giro` works on the disk of the
project, and `lejos` writes 4.4 GB in /var/tmp.
"""
import os, shutil, subprocess, sys, tempfile, threading, time, zipfile

prog, cases = os.path.abspath(sys.argv[1]), sys.argv[2:]
bad = 0

def pack(base, name, *ways, undo=False, trash="/dev/shm/no-existe", pre=()):
    t = time.time()
    r = subprocess.run(list(pre) + [prog, trash, "pack", "undo" if undo else "-", base, name] + list(ways), capture_output=True, text=True)
    print(f"  {time.time() - t:5.2f} s  {r.stderr.strip()}")
    return r.stderr

def check(what, ok):
    global bad
    print("   ", "bien" if ok else "MAL ", what)
    bad += not ok

def tests(path, *which):
    for w in which:
        cmd = {"7z": ["7z", "t", "-bso0", "-bsp0"], "unzip": ["unzip", "-tqq"], "bsdtar": ["bsdtar", "-tf"], "tar": ["tar", "-tf"]}[w] + [path]
        r = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
        check(f"{w} lo lee", r.returncode == 0)
        if r.returncode: print("      ", (r.stderr or r.stdout)[-300:])

DISK = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../.prueba-disco"))

for case in cases:
    print("---", case)
    where = {"lejos": "/var/tmp", "giro": DISK}.get(case, "/dev/shm")
    os.makedirs(where, exist_ok=True)
    home = tempfile.mkdtemp(prefix="prueba-rincon-", dir=where)
    try:
        if case == "grande":
            # Nothing but zeros, so it takes up no room.
            with open(f"{home}/enorme.bin", "wb") as f:
                f.write(b"principio"); f.truncate(5_000_000_123); f.seek(4_600_000_000); f.write(b"en medio")
            open(f"{home}/antes.txt", "w").write("a"); open(f"{home}/zeta.txt", "w").write("z" * 100)
            pack(home, "g.zip", "antes.txt", "enorme.bin", "zeta.txt")
            z = zipfile.ZipFile(f"{home}/g.zip")
            check("tamaño", z.getinfo("enorme.bin").file_size == 5_000_000_123)
            tests(f"{home}/g.zip", "7z", "unzip")
            pack(home, "g.tar.zst", "antes.txt", "enorme.bin", "zeta.txt")
            r = subprocess.run(f"cd {home} && mkdir x && tar --zstd -xSf g.tar.zst -C x && cmp enorme.bin x/enorme.bin && cat x/zeta.txt | wc -c", shell=True, capture_output=True, text=True)
            check("tar.zst igual", r.stdout.strip() == "100")
        if case == "lejos":
            # Named like something already compressed, so it goes as it is and the rest starts past 4 GiB.
            with open(f"{home}/a.zip", "wb") as f: f.truncate(4_400_000_000)
            open(f"{home}/b.txt", "w").write("despues" * 50)
            pack(home, "l.zip", "a.zip", "b.txt")
            z = zipfile.ZipFile(f"{home}/l.zip")
            check("lo de después de 4 GiB", z.read("b.txt") == b"despues" * 50 and z.getinfo("b.txt").header_offset > 1 << 32)
            tests(f"{home}/l.zip", "7z", "unzip")
        if case == "muchos":
            for i in range(70):
                os.makedirs(f"{home}/m/{i}")
                for k in range(1000): open(f"{home}/m/{i}/{k}", "w").write(str(k))
            pack(home, "m.zip", "m")
            z = zipfile.ZipFile(f"{home}/m.zip")
            check(f"{len(z.infolist())} entradas", len(z.infolist()) == 70_071)
            tests(f"{home}/m.zip", "unzip", "7z", "bsdtar")
        if case == "cerrados":
            os.makedirs(f"{home}/c/cerrada"); open(f"{home}/c/cerrada/x", "w").write("x"); open(f"{home}/c/abierto", "w").write("si")
            open(f"{home}/c/cerrado", "w").write("no"); os.mkfifo(f"{home}/c/tubo")
            os.chmod(f"{home}/c/cerrado", 0); os.chmod(f"{home}/c/cerrada", 0)
            for end in ("zip", "tar.gz"):
                out = pack(home, f"c.{end}", "c")
                check("dice qué falta", "menos 2 archivos" in out and "permiso" in out)
            check("lo demás está", sorted(zipfile.ZipFile(f"{home}/c.zip").namelist()) == ["c/", "c/abierto"])
            os.chmod(f"{home}/c/cerrada", 0o700)
        if case == "nombre":
            open(f"{home}/a", "w").write("a")
            for _ in range(3): pack(home, "n.tar.gz", "a")
            check("tres distintos", sorted(os.listdir(home)) == ["a", "n (2).tar.gz", "n (3).tar.gz", "n.tar.gz"])
            out = pack(home, "n.zip", "a", undo=True, trash=f"{home}/Trash")
            check("deshacer lo quita", not os.path.exists(f"{home}/n.zip"))
            pack(home, "sin-final", "a")
            pack(home, "nada.zip", "no-existe")
            check("no queda nada a medias", not [n for n in os.listdir(home) if "parte" in n])
        if case == "cambia":
            for end in ("tar.gz", "zip"):
                with open(f"{home}/c.bin", "wb") as f: f.truncate(3_000_000_000)
                threading.Timer(0.15, lambda: os.truncate(f"{home}/c.bin", 1_000_000)).start()
                out = pack(home, f"v.{end}", "c.bin")
                check("lo dice o lo acabó antes", "cambió" in out or "menos" not in out)
                tests(f"{home}/v.{end}", *(["tar"] if end == "tar.gz" else ["unzip"]))
        if case == "lleno":
            script = f"mount -t tmpfs -o size=3m none {home}; head -c 2500000 /dev/urandom > {home}/r; for e in zip tar tar.gz tar.zst tar.xz; do {prog} /dev/shm/no-existe pack - {home} l.$e r; done; ls -A {home}"
            r = subprocess.run(["unshare", "-rm", "sh", "-c", script], capture_output=True, text=True)
            print(r.stderr, end="")
            check("cinco veces sin espacio", r.stderr.count("no queda espacio") == 5)
            check("no queda nada a medias", r.stdout.split() == ["r"])
        if case == "memoria":
            for kind, data in (("ruido", os.urandom(1 << 20) * 600), ("ceros", bytes(600 << 20))):
                open(f"{home}/{kind}.bin", "wb").write(data)
                for end in ("zip", "tar.gz", "tar.zst"):
                    r = subprocess.run(["python3", "-c", "import resource,subprocess,sys; p=subprocess.run(sys.argv[1:],capture_output=True,text=True); print(p.stderr.strip()[:80], '|', resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss//1024, 'MB')",
                        prog, "/dev/shm/no-existe", "pack", "-", home, f"m.{end}", f"{kind}.bin"], capture_output=True, text=True)
                    print("  ", kind, end, r.stdout.strip()); os.unlink(f"{home}/m.{end}")
                os.unlink(f"{home}/{kind}.bin")
        if case == "giro":
            for i in range(300): os.makedirs(f"{home}/g/{i % 20}", exist_ok=True); open(f"{home}/g/{i % 20}/{i}", "wb").write(os.urandom(2000) * 10)
            open(f"{home}/g/gordo", "wb").write(os.urandom(1 << 20) * 200)
            for end in ("zip", "tar.zst"):
                pack(home, f"g.{end}", "g")
                tests(f"{home}/g.{end}", "bsdtar")
    finally:
        subprocess.run(["chmod", "-R", "u+rwx", home]); shutil.rmtree(home, ignore_errors=True)
        if where == DISK and not os.listdir(DISK): os.rmdir(DISK)
print("TODO BIEN" if not bad else f"{bad} FALLOS")
sys.exit(bool(bad))
