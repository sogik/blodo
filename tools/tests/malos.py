"""Thousands of archives with something changed at random: none may bring the program down, take
forever or write outside.

    malos.py OPTEST SECONDS [SEED]
"""
import multiprocessing, os, random, shutil, subprocess, sys, tempfile, time

prog, limit, seed = os.path.abspath(sys.argv[1]), float(sys.argv[2]), int((sys.argv[3:] or [1])[0])

def bases():
    d = tempfile.mkdtemp(prefix="prueba-base-", dir="/dev/shm"); out = []
    os.makedirs(d + "/c/dentro"); open(d + "/c/uno.txt", "w").write("uno" * 50); open(d + "/c/dentro/dos.bin", "wb").write(os.urandom(3000) + bytes(5000)); os.symlink("uno.txt", d + "/c/liga"); os.link(d + "/c/uno.txt", d + "/c/gemelo"); open(d + "/c/" + "largo" * 30, "w").write("l"); open(d + "/c/gordo", "wb").write(b"abcdefgh" * 50_000)
    def cmd(end, *c):
        subprocess.run([*c], cwd=d, check=True, capture_output=True); out.append((end, open(f"{d}/x.{end}", "rb").read())); os.unlink(f"{d}/x.{end}")
    cmd("zip", "zip", "-qry", "x.zip", "c"); cmd("zip", "zip", "-qry0", "x.zip", "c")
    r = subprocess.run(["zip", "-qr", "-fz", "-", "-"], cwd=d, input=b"hola" * 900, capture_output=True); out.append(("zip", r.stdout))
    cmd("tar", "tar", "--format=gnu", "-cf", "x.tar", "c"); cmd("tar", "tar", "--format=pax", "-cf", "x.tar", "c"); cmd("tar.gz", "tar", "-czf", "x.tar.gz", "c"); cmd("tar.zst", "tar", "--zstd", "-cf", "x.tar.zst", "c")
    subprocess.run([prog, "/dev/shm/no", "pack", "-", d, "x.tar.zst", "c"], capture_output=True); out.append(("tar.zst", open(d + "/x.tar.zst", "rb").read()))
    shutil.rmtree(d); return out

NASTY = [0, 1, 0x7F, 0x80, 0xFF]
def spoil(r, end, data):
    b = bytearray(data)
    if end == "zip":
        # Most of the time in the headers, which is where the numbers are.
        marks = [i for m in (b"PK\1\2", b"PK\3\4", b"PK\5\6", b"PK\6\6", b"PK\6\7") for i in range(len(b)) if b.startswith(m, i)] if len(b) < 200_000 else [0]
        for _ in range(r.choice([1, 1, 2, 4])):
            at = r.choice(marks) + r.randrange(4, 50) if r.random() < .9 else r.randrange(len(b))
            n = r.choice([1, 1, 2, 4, 8])
            for k in range(at, min(at + n, len(b))): b[k] = r.choice(NASTY + [r.randrange(256)])
    elif end == "tar":
        heads = [i for i in range(0, len(b), 512) if b[i + 257:i + 262] == b"ustar"]
        for _ in range(r.choice([1, 1, 2])):
            h = r.choice(heads); at = h + r.choice([r.randrange(500), 124 + r.randrange(12), 156, 100 + r.randrange(8), 136 + r.randrange(12), 157 + r.randrange(20)])
            n = r.choice([1, 1, 2, 8, 12])
            for k in range(at, min(at + n, h + 512)): b[k] = r.choice(NASTY + [0x30 + r.randrange(8), r.randrange(256)])
            # The sum is put right, or it would go no further.
            if r.random() < .95:
                b[h + 148:h + 156] = b" " * 8; b[h + 148:h + 156] = b"%06o\0 " % sum(b[h:h + 512])
        if r.random() < .3:
            k = r.randrange(len(b)); b[k] = r.randrange(256)
    else:
        for _ in range(r.choice([1, 2, 5])): b[r.randrange(min(len(b), r.choice([30, 200, len(b)])))] = r.randrange(256)
    if r.random() < .1: del b[r.randrange(len(b)):]
    return bytes(b)

def worker(k, bases, out):
    r = random.Random(seed * 1000 + k); began = time.time(); n = 0; slow = 0
    home = tempfile.mkdtemp(prefix="prueba-malos-", dir="/dev/shm")
    while time.time() - began < limit:
        end, data = r.choice(bases); bad = spoil(r, end, data); box = f"{home}/{n}"; os.mkdir(box); ark = f"{box}/x.{end}"
        open(ark, "wb").write(bad); t = time.time()
        free = shutil.disk_usage("/dev/shm").free
        try: p = subprocess.run([prog, "/dev/shm/no", "unpack", "-", "-", ark], capture_output=True, text=True, errors="replace", timeout=10); why = f"código {p.returncode}: {p.stderr[-300:]}" if p.returncode else ""
        except subprocess.TimeoutExpired: why = "no acaba"
        slow = max(slow, time.time() - t); n += 1
        if not why and os.path.exists(box + "/x.parte") or any(".parte" in f for f in os.listdir(box)): why = why or "queda a medias"
        if sorted(os.listdir(home)) != [str(n - 1)]: why = why or f"fuera: {os.listdir(home)}"
        if why:
            keep = f"/dev/shm/prueba-malo-{seed}-{k}-{n}.{end}"; open(keep, "wb").write(bad); out.put((why, keep))
        subprocess.run(["chmod", "-R", "u+rwx", box]) if not os.access(box, os.W_OK) else None
        shutil.rmtree(box, ignore_errors=True)
        if os.path.exists(box): subprocess.run(["chmod", "-R", "u+rwx", box]); shutil.rmtree(box)
        for f in os.listdir(home): shutil.rmtree(f"{home}/{f}", ignore_errors=True)
    shutil.rmtree(home); out.put(("n", n, slow))

if __name__ == "__main__":
    b = bases(); q = multiprocessing.Queue(); ps = [multiprocessing.Process(target=worker, args=(k, b, q)) for k in range(6)]
    [p.start() for p in ps]; total = 0; slow = 0; faults = {}; left = 6
    while left:
        x = q.get()
        if x[0] == "n": total += x[1]; slow = max(slow, x[2]); left -= 1
        else: faults.setdefault(x[0][:160], []).append(x[1])
    [p.join() for p in ps]
    print(f"{total} archivos, el más lento {slow * 1000:.0f} ms, {sum(map(len, faults.values()))} fallos")
    for why, where in list(faults.items())[:12]: print(len(where), "x", why.strip(), "\n    ", where[0])
