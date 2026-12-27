"""How long it takes to take a big archive apart, us and the rest.

    extraer_medir.py OPTEST FOLDER BOX [ours|all] [KIND...]     BOX is a new folder on the disk to measure
"""
import os, shutil, subprocess, sys, time

prog, src, box = [os.path.abspath(a) for a in sys.argv[1:4]]
every, only = sys.argv[4:5] == ["all"], sys.argv[5:]
base, name = os.path.split(src)
os.makedirs(box, exist_ok=False)

def timed(cmd, cwd):
    t = time.time(); r = subprocess.run(cmd, cwd=cwd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, errors="replace"); t = time.time() - t
    return t, r

try:
    for kind, end, others in [
        ("zip", "zip", [["unzip", "-qq"], ["7z", "x", "-y", "-bso0", "-bsp0"], ["bsdtar", "-xf"]]),
        ("tar", "tar", [["tar", "-xf"], ["bsdtar", "-xf"]]),
        ("tar.gz", "tar.gz", [["tar", "-xzf"], ["bsdtar", "-xf"]]),
        ("tar.zst", "tar.zst", [["tar", "--zstd", "-xf"], ["bsdtar", "-xf"]]),
        ("zst-gnu", "tar.zst", [["tar", "--zstd", "-xf"]]),
        ("tar.xz", "tar.xz", [["tar", "-xJf"], ["bsdtar", "-xf"]]),
    ]:
        if only and kind not in only: continue
        ark = f"{box}/m.{end}"
        if kind == "zst-gnu": subprocess.run(["tar", "--zstd", "-cf", ark, name], cwd=base, check=True)
        else:
            r = subprocess.run([prog, "/dev/shm/no", "pack", "-", base, f"m.{end}", name], capture_output=True, text=True)
            shutil.move(f"{base}/m.{end}", ark)
        line = []
        for _ in range(3):
            t, r = timed([prog, "/dev/shm/no", "unpack", "-", "-", ark], box)
            line.append(f"{t * 1000:.0f}")
            if not r.stderr.startswith("bien"): line.append(r.stderr.strip())
            shutil.rmtree(f"{box}/{name}")
        text = f"{kind:8} {os.path.getsize(ark) / 1e6:6.1f} MB  nosotros {' '.join(line)} ms"
        if every:
            for o in others:
                d = f"{box}/otro"; os.mkdir(d)
                t, r = timed(o + [ark], d)
                text += f"  | {o[0]} {t * 1000:.0f}{'' if r.returncode == 0 else ' MAL ' + r.stderr[-80:]}"
                shutil.rmtree(d)
        print(text, flush=True)
        os.unlink(ark)
finally:
    shutil.rmtree(box, ignore_errors=True)
