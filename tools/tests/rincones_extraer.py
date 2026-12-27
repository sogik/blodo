"""Archives that are odd, broken or made to do harm.

    rincones_extraer.py OPTEST [CASE...]
"""
import gzip, io, os, random, shutil, stat, struct, subprocess, sys, tarfile, tempfile, zipfile, zlib

prog, only = os.path.abspath(sys.argv[1]), sys.argv[2:]
bad = 0
TRASH = "/dev/shm/no-existe"

def run(ark, undo=False, trash=TRASH, pre=()):
    r = subprocess.run(list(pre) + [prog, trash, "unpack", "undo" if undo else "-", "-", ark], capture_output=True, text=True, errors="replace")
    if r.returncode: return f"SE HA CAÍDO {r.returncode} {r.stderr[:300]}"
    return r.stderr.strip()

def check(what, ok, more=""):
    global bad
    print("  ", "bien" if ok else "MAL ", what, "" if ok else more)
    bad += not ok

def files(d):
    out = {}
    for h, ds, fs in os.walk(d):
        for n in ds + fs:
            p = os.path.join(h, n); st = os.lstat(p)
            out[os.path.relpath(p, d)] = "->" + os.readlink(p) if stat.S_ISLNK(st.st_mode) else "/" if stat.S_ISDIR(st.st_mode) else open(p, "rb").read() if st.st_size < 1 << 20 else st.st_size
    return out

def case(name, make, look, end="zip"):
    if only and name.split()[0] not in only: return
    home = tempfile.mkdtemp(prefix="prueba-raro-", dir="/dev/shm")
    box = os.path.join(home, "dentro"); os.mkdir(box)
    try:
        ark = os.path.join(box, "raro." + end)
        make(ark)
        said = run(ark)
        got = files(box); got.pop("raro." + end, None)
        print(f"--- {name}: {said}")
        left = [k for k in got if ".parte" in k]
        check("no queda nada a medias", not left, left)
        check("nada fuera", sorted(os.listdir(home)) == ["dentro"], os.listdir(home))
        look(said, got, box, ark)
    finally:
        subprocess.run(["chmod", "-R", "u+rwx", home]); shutil.rmtree(home, ignore_errors=True)

def z(entries, comment=b"", prefix=b""):
    def make(ark):
        with zipfile.ZipFile(ark, "w", 8) as f:
            for n, data, *mode in entries:
                i = zipfile.ZipInfo("x"); i.filename = n; i.compress_type = 8
                if mode: i.create_system = 3; i.external_attr = mode[0] << 16
                f.writestr(i, data)
            f.comment = comment
        if prefix:
            data = open(ark, "rb").read(); open(ark, "wb").write(prefix + data)
    return make

def t(entries, how="w"):
    def make(ark):
        with tarfile.open(ark, how, format=tarfile.PAX_FORMAT) as f:
            for n, data, *rest in entries:
                i = tarfile.TarInfo(n); i.mode = 0o644; i.mtime = 1_000_000_000
                for k, v in (rest[0] if rest else {}).items(): setattr(i, k, v)
                i.size = len(data) if i.type == tarfile.REGTYPE else 0
                f.addfile(i, io.BytesIO(data))
    return make

LINK = {"type": tarfile.SYMTYPE}
def raw_zip(name, data, made=0, flags=0):
    """A zip written by hand, with a name that is only bytes."""
    c = zlib.compress(data)[2:-4]; crc = zlib.crc32(data)
    common = struct.pack("<HHHHHIIIHH", 20, flags, 8, 0x6000, 0x5021, crc, len(c), len(data), len(name), 0)
    local = b"PK\3\4" + common + name + c
    cd = b"PK\1\2" + bytes([20, made]) + common + struct.pack("<HHHII", 0, 0, 0, 0x20, 0) + name
    return local + cd + b"PK\5\6" + struct.pack("<HHHHIIH", 0, 0, 1, 1, len(cd), len(local), 0)

# --- names that lead out
case("fuera zip", z([("bueno/a.txt", b"a"), ("../malo.txt", b"m"), ("bueno/../../malo2.txt", b"m"), ("/raiz.txt", b"r"), ("bueno/./b.txt", b"b")]),
     lambda said, got, box, ark: check("lo bueno sale y lo malo se cuenta", got == {"raro": "/", "raro/bueno": "/", "raro/bueno/a.txt": b"a", "raro/bueno/b.txt": b"b", "raro/raiz.txt": b"r"} and "menos 2 archivos" in said, got))
case("fuera tar", t([("bueno/a.txt", b"a"), ("../malo.txt", b"m"), ("/raiz.txt", b"r"), ("d", b"", {"type": tarfile.LNKTYPE, "linkname": "../../../etc/passwd"})]),
     lambda said, got, box, ark: check("lo bueno sale y lo malo se cuenta", got == {"raro": "/", "raro/bueno": "/", "raro/bueno/a.txt": b"a", "raro/raiz.txt": b"r"} and "menos 2 archivos" in said, got), "tar")
def trap(said, got, box, ark):
    check("no se escribe a través del enlace", not os.path.exists("/dev/shm/prueba-trampa/robado.txt") and not os.path.exists("/dev/shm/prueba-trampa/n"), got)
    shutil.rmtree("/dev/shm/prueba-trampa", ignore_errors=True)
os.makedirs("/dev/shm/prueba-trampa", exist_ok=True)
case("trampa tar", t([("c", b"", {**LINK, "linkname": "/dev/shm/prueba-trampa"}), ("c/robado.txt", b"x"), ("c/n/m", b"", {**LINK, "linkname": "y"}), ("e", b"", {"type": tarfile.LNKTYPE, "linkname": "c/z"})]), trap, "tar")
os.makedirs("/dev/shm/prueba-trampa", exist_ok=True)
case("trampa zip", z([("c", b"/dev/shm/prueba-trampa", stat.S_IFLNK | 0o777), ("c/robado.txt", b"x"), ("c/n/m", b"y", stat.S_IFLNK | 0o777)]), trap)

# --- several with one name, and things that get in each other's way
case("repetidos zip", z([("a.txt", b"uno"), ("b.txt", b"b"), ("a.txt", b"dos y ultimo")]),
     lambda said, got, box, ark: check("vale el último", got == {"raro": "/", "raro/a.txt": b"dos y ultimo", "raro/b.txt": b"b"}, got))
case("repetidos tar", t([("d/a.txt", b"uno"), ("d/b.txt", b"b"), ("d/a.txt", b"dos y ultimo"), ("d/g", b"1" * 600_000), ("d/g", b"2" * 700_000), ("d/b.txt", b"", {**LINK, "linkname": "a.txt"})]),
     lambda said, got, box, ark: check("vale el último", got == {"d": "/", "d/a.txt": b"dos y ultimo", "d/b.txt": "->a.txt", "d/g": b"2" * 700_000}, {k: v if len(v) < 99 else len(v) for k, v in got.items()}), "tar")
case("choque zip", z([("a", b"archivo"), ("a/b.txt", b"dentro")]), lambda said, got, box, ark: check("sale uno y se dice", "menos 1 archivo" in said and len(got) >= 1, got))

# --- old and strange names
def bytes_zip(name, **k): return lambda ark: open(ark, "wb").write(raw_zip(name, b"hola", **k))
case("viejo cp850", bytes_zip("Ñandú está ÁÉÍ.txt".encode("cp850")), lambda said, got, box, ark: check("letras de DOS", list(got) == ["Ñandú está ÁÉÍ.txt"], got))
case("viejo barras", bytes_zip(b"una\\dos\\tres.txt"), lambda said, got, box, ark: check("barras de Windows", got.get("una/dos/tres.txt") == b"hola", got))
case("viejo utf8", bytes_zip("日本.txt".encode()), lambda said, got, box, ark: check("UTF-8 sin decirlo", list(got) == ["日本.txt"], got))
def mixed_zip(ark):
    # A Unix zipfile directory in CP437 and its contents in UTF-8.
    name = "vacía Ω"
    with zipfile.ZipFile(ark, "w") as f:
        f.mkdir("carpeta/")
        f.writestr(name + "/nota.txt", b"hola")
    data = open(ark, "rb").read().replace(b"carpeta/", (name + "/").encode("cp437"))
    open(ark, "wb").write(data)
case("viejo cp437", mixed_zip, lambda said, got, box, ark: check("una sola carpeta", got == {"vacía Ω": "/", "vacía Ω/nota.txt": b"hola"}, got))
case("viejo unix", bytes_zip(b"raro\xff", made=3), lambda said, got, box, ark: check("bytes de Unix", list(map(os.fsencode, got)) == [b"raro\xff"], got))
def zone(said, got, box, ark):
    m = os.stat(os.path.join(box, "f.txt")).st_mtime
    import time; check("la fecha de DOS es hora local", time.localtime(m)[:5] == (2020, 1, 1, 12, 0), time.localtime(m))
case("viejo fecha", bytes_zip(b"f.txt"), zone)
case("largo", z([("x" * 300 + ".txt", b"1"), ("y" * 254 + "/z", b"2")]), lambda said, got, box, ark: check("se acorta y sigue siendo .txt", any(k.endswith(".txt") and len(os.path.basename(k)) == 255 for k in got) and len(got) == 4, [k[-20:] for k in got]))

# --- nothing, little, or something else
case("vacio zip", z([]), lambda said, got, box, ark: check("lo dice", "está vacío" in said and not got, got))
case("vacio tar", lambda ark: open(ark, "wb").write(bytes(10240)), lambda said, got, box, ark: check("lo dice", "está vacío" in said and not got, got), "tar")
case("carpeta", z([("solo/", b"")]), lambda said, got, box, ark: check("sale la carpeta", got == {"solo": "/"}, got))
case("comentario", z([("a.txt", b"a")], comment=b"PK\5\6 hola " * 500), lambda said, got, box, ark: check("sale", got == {"a.txt": b"a"}, got))
case("programa", z([("a.txt", b"a"), ("b.txt", b"b")], prefix=b"MZ" + bytes(70_000)), lambda said, got, box, ark: check("sale", got.get("raro/b.txt") == b"b", got), "exe")
case("mentira", lambda ark: open(ark, "wb").write(b"esto no es un zip" * 99), lambda said, got, box, ark: check("lo dice", said.startswith("MAL") and not got, got))
case("nada", lambda ark: open(ark, "wb").close(), lambda said, got, box, ark: check("lo dice", said.startswith("MAL") and not got, {k: len(v) for k, v in got.items()}))
TEXT = b"una linea cualquiera\n" * 100_000
case("suelto gz", lambda ark: open(ark, "wb").write(gzip.compress(TEXT)), lambda said, got, box, ark: check("sale sin .gz", got == {"raro.txt": len(TEXT)}, got), "txt.gz")
for kind, cmd in (("xz", ["xz", "-c"]), ("zst", ["zstd", "-qc"]), ("bz2", ["bzip2", "-c"]), ("lz4", ["lz4", "-qc"])):
    case(f"suelto {kind}", lambda ark: open(ark, "wb").write(subprocess.run(cmd, input=TEXT, capture_output=True).stdout), lambda said, got, box, ark: check(f"sale sin .{kind}", got == {"raro.txt": len(TEXT)}, got), "txt." + kind)
case("suelto cero", lambda ark: open(ark, "wb").write(gzip.compress(b"")), lambda said, got, box, ark: check("sale vacío", got == {"raro.txt": b""}, got), "txt.gz")

# --- broken
def cut(make, part):
    def f(ark):
        make(ark); os.truncate(ark, int(os.path.getsize(ark) * part))
    return f
def spoil(make, at, n=1):
    def f(ark):
        make(ark); size = os.path.getsize(ark)
        with open(ark, "r+b") as g:
            g.seek(int(size * at)); old = g.read(n); g.seek(int(size * at)); g.write(bytes(b ^ 0x55 for b in old))
    return f
rnd = random.Random(7)
MANY = [(f"d/{i:03}.bin", rnd.randbytes(20_000) + bytes(20_000)) for i in range(100)]
some = lambda said, got, box, ark: check("sale lo que se puede y lo dice", said.startswith("MAL") and "dañado" in said and 20 < len(got) < 103 and [k for k, v in sorted(got.items()) if v != dict(MANY).get(k, v)] in ([], [max(got)]), (len(got), [(k, len(v)) for k, v in got.items() if v != dict(MANY).get(k, v)]))
case("cortado zip", cut(z(MANY), .6), some)
case("cortado tar.gz", cut(t(MANY, "w:gz"), .6), some, "tar.gz")
case("cortado tar", cut(t(MANY), .6), some, "tar")
case("cortado tar.xz", cut(t(MANY, "w:xz"), .6), some, "tar.xz")
case("roto zip", spoil(z(MANY), .5), lambda said, got, box, ark: check("falta solo uno", "menos 1 archivo" in said and "dañado" in said and len(got) == 100, len(got)))
case("roto tar.gz", spoil(t(MANY, "w:gz"), .5, 40), some, "tar.gz")
case("cortado gz", cut(lambda ark: open(ark, "wb").write(gzip.compress(rnd.randbytes(3_000_000))), .6), lambda said, got, box, ark: check("no sale nada", said.startswith("MAL") and "dañado" in said and not got, got), "bin.gz")

# --- written to bring it down
def tiny_zip64(ark):
    # 42 bytes: only the mark of a big zip and the end, with nothing before.
    open(ark, "wb").write(b"PK\6\7" + struct.pack("<IQI", 0, 1 << 40, 1) + b"PK\5\6" + struct.pack("<HHHHIIH", 0, 0, 1, 1, 46, 0, 0))
case("bomba mini", tiny_zip64, lambda said, got, box, ark: check("lo dice", said.startswith("MAL") and not got, got))
def giants(sizes, kind=0, packed=None):
    """Files that say they take up `sizes`, each in the place for big ones."""
    def f(ark):
        out, cd = b"", b""
        for i, n in enumerate(sizes):
            name = f"f{i}".encode(); c = zlib.compress(b"hola")[2:-4]; crc = zlib.crc32(b"hola")
            extra = struct.pack("<HHQ", 1, 8, n)
            common = struct.pack("<HHHHHIIIHH", 45, 0, 8, 0x6000, 0x5021, crc, len(c), 0xFFFFFFFF, len(name), len(extra))
            cd += b"PK\1\2" + bytes([45, 3]) + common + struct.pack("<HHHII", 0, 0, 0, (kind | 0o644) << 16, len(out)) + name + extra
            out += b"PK\3\4" + common + name + extra + c
        open(ark, "wb").write(out + cd + b"PK\5\6" + struct.pack("<HHHHIIH", 0, 0, len(sizes), len(sizes), len(cd), len(out), 0))
    return f
calm = lambda said, got, box, ark: check("lo dice", said.startswith("MAL") and ("no cabe" in said or "dañado" in said), said)
case("bomba dos", giants([1 << 63, 1 << 63]), calm)
case("bomba muchos", giants([(1 << 56) - 1] * 300), calm)
case("bomba enlace", giants([1 << 45, 1 << 62], stat.S_IFLNK), calm)
case("bomba lista", lambda ark: (open(ark, "wb").close(), os.truncate(ark, 3 << 30), open(ark, "r+b").seek(0), open(ark, "ab").write(b"PK\5\6" + struct.pack("<HHHHIIH", 0, 0, 9, 9, (3 << 30) - 1, 0, 0))), lambda said, got, box, ark: check("lo dice sin leer 3 GB", said.startswith("MAL"), said))
def many(ark):
    # More than fit in the count of the end, by a program that did not know of big ones.
    with zipfile.ZipFile(ark, "w", 0) as f:
        for i in range(66_000): f.writestr(f"m/{i:05}", b"")
    b = bytearray(open(ark, "rb").read()); at = b.rindex(b"PK\5\6"); cut = b.rindex(b"PK\6\6")
    head = b[at:]; count, size, start = 66_000, *struct.unpack("<QQ", b[cut + 40:cut + 56])
    head[8:20] = struct.pack("<HHII", count & 0xFFFF, count & 0xFFFF, size, start); open(ark, "wb").write(b[:cut] + head)
case("cuenta corta", many, lambda said, got, box, ark: check("salen todos", len(got) == 66_001, len(got)))
SKIP = struct.pack("<II", 0x184D2A50, 5) + b"hueco"
def pack_z(data, *how): return subprocess.run(["zstd", "-qc", *how], input=data, capture_output=True).stdout
case("zst cero", lambda ark: open(ark, "wb").write(pack_z(b"")), lambda said, got, box, ark: check("sale vacío", got == {"raro.txt": b""}, got), "txt.zst")
case("zst solo hueco", lambda ark: open(ark, "wb").write(SKIP * 3), lambda said, got, box, ark: check("sale vacío", got == {"raro.txt": b""}, got), "txt.zst")
case("zst con huecos", lambda ark: open(ark, "wb").write(SKIP + b"".join(subprocess.run(["zstd", "-qc", "--stream-size=1000"], input=bytes([65 + i]) * 1000, capture_output=True).stdout + SKIP + pack_z(b"") for i in range(9)) + pack_z(b"z" * 40_000_000) + SKIP), lambda said, got, box, ark: check("sale todo", got == {"raro.txt": 40_009_000}, got), "txt.zst")
case("zst hueco enorme", lambda ark: (open(ark, "wb").write(struct.pack("<II", 0x184D2A50, 0xFFFFFFF0)), os.truncate(ark, 8 + 0xFFFFFFF0), open(ark, "ab").write(pack_z(b"fin"))), lambda said, got, box, ark: check("sale sin leer 4 GB en memoria", got == {"raro.txt": b"fin"}, got), "txt.zst")
case("zst de tar vacio", lambda ark: open(ark, "wb").write(pack_z(bytes(10240))), lambda said, got, box, ark: check("lo dice", "está vacío" in said and not got, got), "tar.zst")

# --- with a password
def locked(kind):
    def f(ark):
        d = tempfile.mkdtemp(dir="/dev/shm", prefix="prueba-clave-"); open(d + "/secreto.txt", "w").write("s" * 100)
        subprocess.run(["7z", "a", "-t" + kind, "-pclave", "-bso0", "-bsp0", ark, "secreto.txt"], cwd=d); shutil.rmtree(d)
    return f
for kind in ("zip", "7z"):
    case(f"clave {kind}", locked(kind), lambda said, got, box, ark: check("lo dice", "contraseña" in said and not got, got), kind)

# --- holes, pipes and other names
def holes(ark):
    d = tempfile.mkdtemp(dir="/dev/shm", prefix="prueba-hueco-")
    with open(d + "/disco.img", "wb") as f: f.write(b"principio"); f.truncate(50_000_000); f.seek(30_000_000); f.write(b"medio")
    open(d + "/otro.txt", "w").write("otro"); subprocess.run(["tar", "-cSf", ark, "disco.img", "otro.txt"], cwd=d); shutil.rmtree(d)
case("huecos", holes, lambda said, got, box, ark: check("sale entero y con huecos", got.get("raro/disco.img") == 50_000_000 and got.get("raro/otro.txt") == b"otro" and os.stat(box + "/raro/disco.img").st_blocks < 1000, got), "tar")
def twins(ark):
    d = tempfile.mkdtemp(dir="/dev/shm", prefix="prueba-gemelo-"); os.mkdir(d + "/g"); open(d + "/g/uno", "w").write("mismo"); os.link(d + "/g/uno", d + "/g/dos"); os.symlink("uno", d + "/g/tres"); os.link(d + "/g/tres", d + "/g/cuatro", follow_symlinks=False); os.mkfifo(d + "/g/tubo")
    subprocess.run(["tar", "-cf", ark, "g"], cwd=d); shutil.rmtree(d)
case("gemelos", twins, lambda said, got, box, ark: check("siguen siendo el mismo", got == {"g": "/", "g/uno": b"mismo", "g/dos": b"mismo", "g/tres": "->uno", "g/cuatro": "->uno"} and os.stat(box + "/g/uno").st_nlink == 2, got), "tar")
def modes(said, got, box, ark):
    m = lambda n: oct(stat.S_IMODE(os.stat(f"{box}/{n}").st_mode))
    check("permisos", (m("p"), m("p/x")) == ("0o555", "0o755"), (m("p"), m("p/x")))
    check("sin permisos de otro", m("p/s") == "0o755", m("p/s"))
case("permisos", t([("p", b"", {"type": tarfile.DIRTYPE, "mode": 0o555}), ("p/x", b"#!", {"mode": 0o777}), ("p/s", b"s", {"mode": 0o6755}), ("p/q", b"", {"type": tarfile.DIRTYPE, "mode": 0o500}), ("p/q/z", b"z")]), modes, "tar")

# --- twice, taken back, and with no room
if not only or "otra" in only:
    print("--- otra vez, y deshacer")
    d = tempfile.mkdtemp(prefix="prueba-otra-", dir="/dev/shm"); z([("a.txt", b"a"), ("b.txt", b"b")])(d + "/f.zip")
    for _ in range(2): run(d + "/f.zip")
    check("no pisa nada", sorted(os.listdir(d)) == ["f", "f (2)", "f.zip"], os.listdir(d))
    said = run(d + "/f.zip", undo=True, trash=d + "/Trash"); check("deshacer lo quita", not os.path.exists(d + "/f (3)") and "deshecho" in said, said)
    z([("n/a.bin", rnd.randbytes(3_000_000)), ("n/b.bin", rnd.randbytes(3_000_000))])(d + "/g.zip"); subprocess.run(["bsdtar", "-czf", d + "/g.tar.gz", "@" + d + "/g.zip"])
    os.mkdir(d + "/lleno")
    r = subprocess.run(["unshare", "-rm", "sh", "-c", f"mount -t tmpfs -o size=8m none {d}/lleno; cp {d}/g.zip {d}/lleno; {prog} {TRASH} unpack - - {d}/lleno/g.zip; rm {d}/lleno/g.zip; cp {d}/g.tar.gz {d}/lleno; {prog} {TRASH} unpack - - {d}/lleno/g.tar.gz; ls -A {d}/lleno"], capture_output=True, text=True)
    print(r.stderr.strip()); check("dicen que no cabe y no dejan nada", "no cabe" in r.stderr and "no queda espacio" in r.stderr and r.stdout.split() == ["g.tar.gz"], r.stdout)
    shutil.rmtree(d)

print("TODO BIEN" if not bad else f"{bad} FALLOS")
sys.exit(bool(bad))
