"""The search in subfolders, in a real window: nest_find.py FOLDER [demo]"""
import sys, os, time
sys.path.insert(0, os.path.dirname(__file__))
from nest import *
S = os.environ.get("PRUEBAS", "/tmp/explorer-pruebas")
OUT = os.environ["NEST"]
X0, Y0 = 50, 64
SIDE, BAR, HEAD, ROW = 212, 56, 32, 30
row = lambda n: (X0 + SIDE + 120, Y0 + BAR + HEAD + n * ROW + 15)
where = sys.argv[1]
log = os.environ["NEST"] + "/find.log"


def rss(pid):
    for line in open(f"/proc/{pid}/status"):
        if line.startswith("VmRSS"):
            return int(line.split()[1]) // 1024


def cpu(pid):
    f = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
    return (int(f[11]) + int(f[12])) * 10


k = kwin()
try:
    a = app(f"{S}/bin/explorer", args=(where,), log="find.log")
    time.sleep(0.8)
    p = Pretend()

    def snap(name, wait=0.3):
        time.sleep(wait)
        shot(f"{OUT}/find-{name}.png")
        print(f"{name:14} {'vivo' if a.poll() is None else f'MUERTO {a.poll()}'}  {rss(a.pid)} MB  {cpu(a.pid)} ms de CPU")
    snap("0")
    p.key(33, (CTRL,)); snap("1-ctrl-f")
    for i, w in enumerate(["m", "a", "i", "n"]):
        p.write(w); time.sleep(0.12)
    snap("2-main")
    p.key(DOWN); p.key(DOWN); snap("3-abajo")
    p.key(ENTER, (CTRL,)); snap("4-su-carpeta")
    p.key(LEFT, (ALT,)); snap("5-vuelta")
    p.key(ESC); snap("6-esc")
    p.key(33, (CTRL,)); time.sleep(0.05)
    p.write("zzqzz"); snap("7-nada")
    p.key(ESC); snap("8-esc")
    before = cpu(a.pid)
    time.sleep(1.0)
    print("CPU en reposo en 1 s:", cpu(a.pid) - before, "ms")
    a.terminate(); a.wait(3)
finally:
    k.terminate(); k.wait(5)
print(open(log).read()[-3000:])
