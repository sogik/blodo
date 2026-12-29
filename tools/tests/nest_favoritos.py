"""The favourites of the side bar in a real window: putting them, opening them, taking them out, two windows that do
it at once, one whose folder is gone, and more of them than there is room for."""
import os, re, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
from nest import *
S = os.environ.get("PRUEBAS", "/tmp/explorer-pruebas"); OUT = os.environ["NEST"]; W = f"/dev/shm/prueba-favoritos{os.environ.get('N', '')}"
CONF = W + "/.config/explorer/settings.conf"
bad = 0
def check(what, ok, more=""):
    global bad; bad += not ok; print("  ", "bien" if ok else "MAL ", what, "" if ok else more, flush=True)
shutil.rmtree(W, ignore_errors=True)
for d in ("a uno", "b dos ñ %", "c tres", "Documents"): os.makedirs(f"{W}/{d}")
for n in range(30): os.makedirs(f"{W}/muchas/m{n:02}")
for n in range(60): open(f"{W}/c tres/f{n:02}", "w").close()
def shown(log): return re.findall(r"^\S+ \S+ to show \d+ items of (.*?)(?:, remembered)?$", open(f"{OUT}/{log}").read(), re.M)
def kept():
    try: return next((l.split("=", 1)[1].split() for l in open(CONF).read().splitlines() if l.startswith("places")), [])
    except FileNotFoundError: return None
def eventually(what, end=2.0):
    until = time.time() + end
    while time.time() < until and not what(): time.sleep(0.01)
    return what()
X0, Y0, SIDE = 50, 64, 212
row = lambda n: 88 + 30 * n + 15
# After home and documents there is a gap, and then come the favourites.
own = lambda n: 56 + 10 + 2 * 32 + 8 + 32 * n + 16
k = kwin()
def start(log, *args):
    a = app(f"{S}/bin/explorer", args=args, log=log, home=W); time.sleep(0.7); return a
def side(name):
    """The pixels of the side bar, without the disks."""
    return shot(f"{OUT}/fav-{name}.png").crop((X0, Y0 + 56, X0 + SIDE, Y0 + 730))
try:
    a = start("fav.log", W); p = Pretend(); p.move(700, 700); time.sleep(0.1)
    click = lambda x, y, **m: (p.click(X0 + x, Y0 + y, **m), time.sleep(0.12))
    key = lambda c, *m: (p.key(c, m), time.sleep(0.12))
    D = 32
    none = side("0")
    click(SIDE + 60, row(1)); key(D, CTRL); check("ctrl d la guarda", eventually(lambda: kept() == [f"file://{W}/b%20dos%20%C3%B1%20%25"]), kept()); one = side("1"); check("y se ve", one.tobytes() != none.tobytes())
    click(60, own(0)); check("pulsarla la abre", eventually(lambda: shown("fav.log")[-1] == W + "/b dos ñ %"), shown("fav.log")); key(LEFT)
    # The right button and the keyboard, and the list keeps the focus after it.
    click(60, own(0), code=0x111); key(DOWN); key(DOWN); key(DOWN); key(ENTER); check("se quita desde su menú", eventually(lambda: kept() == []), kept())
    p.move(X0 + 700, Y0 + 600); time.sleep(0.2); check("y desaparece", side("2").tobytes() == none.tobytes())
    key(DOWN); key(ENTER); check("el teclado sigue en la lista", eventually(lambda: shown("fav.log")[-1] != W), shown("fav.log")); key(LEFT)
    # Two windows that know nothing of each other.
    click(SIDE + 60, row(0)); key(D, CTRL); b = start("fav2.log", W + "/muchas"); key(D, CTRL); time.sleep(0.2)
    check("otra ventana añade la suya y no pisa la primera", eventually(lambda: kept() == [f"file://{W}/a%20uno", f"file://{W}/muchas"]), kept()); b.terminate(); b.wait(3); a.terminate(); a.wait(3)
    a = start("fav.log", W + "/c tres"); click(60, own(1)); check("al volver a abrir están", eventually(lambda: shown("fav.log")[-1] == W + "/muchas"), shown("fav.log"))
    # One whose folder is gone says so, and does not take the window anywhere.
    shutil.rmtree(W + "/a uno"); click(60, own(0)); time.sleep(0.3); check("la que ya no existe no lleva a ningún sitio", shown("fav.log")[-1] == W + "/muchas" and a.poll() is None, shown("fav.log")[-2:]); shot(OUT + "/fav-3.png")
    # More than there is room for.
    p.move(X0 + 700, Y0 + 700); key(30, CTRL); key(D, CTRL); check("treinta de una vez", eventually(lambda: len(kept()) == 32), len(kept())); full = side("4")
    p.move(X0 + 60, Y0 + 300); [(p.wheel(15), time.sleep(0.02)) for _ in range(60)]; time.sleep(0.6); end = side("5"); check("la rueda la mueve", end.tobytes() != full.tobytes())
    # The disks are at the end, and a press goes to what is under the pointer.
    n = len(shown("fav.log")); click(60, 730 - 48); check("al final están los discos", eventually(lambda: len(shown("fav.log")) > n and not shown("fav.log")[-1].startswith(W)), shown("fav.log")[n:])
    click(SIDE + 60, 400, code=0x110); key(LEFT); click(60, 730 - 8 - 60 * 3 - 14 - 40 - 16); time.sleep(0.2); last = shown("fav.log")[-1]; check("y encima, la última favorita", last.startswith(W + "/muchas/m2"), last)
    [(p.move(X0 + 60, Y0 + 300), p.wheel(-15), time.sleep(0.02)) for _ in range(60)]; time.sleep(0.6); p.move(X0 + 700, Y0 + 700); time.sleep(0.2); click(60, own(1)); check("y vuelve al principio", eventually(lambda: shown("fav.log")[-1] == W + "/muchas"), shown("fav.log")[-1:])
    a.terminate(); a.wait(3)
finally:
    k.terminate(); k.wait(5); shutil.rmtree(W)
print("TODO BIEN" if not bad else f"{bad} FALLOS"); sys.exit(bad > 0)
