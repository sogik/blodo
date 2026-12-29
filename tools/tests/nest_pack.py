"""Compressing and taking apart with the mouse and the keyboard, in a real window."""
import os, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
from nest import *
S = os.environ.get("PRUEBAS", "/tmp/explorer-pruebas"); OUT = os.environ["NEST"]; W = "/dev/shm/prueba-ventana"
X0, Y0 = 50, 64
SIDE, BAR, HEAD, ROW, CARD_W, CRATE_H = 212, 56, 32, 30, 460, 234
row = lambda n: (X0 + SIDE + 120, Y0 + BAR + HEAD + n * ROW + 15)
shutil.rmtree(W, ignore_errors=True); os.makedirs(W + "/casa"); os.makedirs(W + "/algo/fotos/mar"); 
for i in range(3): open(f"{W}/algo/fotos/f{i}.txt", "w").write("hola " * 9999)
open(W + "/algo/nota.txt", "w").write("nota")
bad = 0
def check(what, ok, more=""):
    global bad; bad += not ok; print("  ", "bien" if ok else "MAL ", what, "" if ok else more, flush=True)
k = kwin()
try:
    a = app(f"{S}/bin/explorer", args=(W + "/algo",), log="pack.log", home=W + "/casa")
    p = Pretend(); time.sleep(0.8)
    im = shot(f"{OUT}/pack-0.png"); w, h = 1180, 760
    card = lambda x, y: (X0 + (w - CARD_W) / 2 + x, Y0 + (h - CRATE_H) / 2 + y)
    here = lambda: sorted(os.listdir(W + "/algo"))
    # With the keyboard: all of it, ctrl shift e, a name, down for the next format, enter.
    p.click(*row(0)); p.key(30, (CTRL,)); p.key(18, (CTRL, SHIFT)); time.sleep(0.2)
    p.write("todo"); p.key(DOWN); time.sleep(0.15); shot(f"{OUT}/pack-1.png"); p.key(ENTER); time.sleep(0.5)
    check("todo.tar.zst con el teclado", here() == ["fotos", "nota.txt", "todo.tar.zst"], here()); shot(f"{OUT}/pack-2.png")
    # With the mouse: the menu of the first one, compress, a format, the button.
    p.click(*row(0)); p.click(*row(0), code=0x111); time.sleep(0.2); shot(f"{OUT}/pack-3.png")
    p.click(row(0)[0] + 60, row(0)[1] + 7 + 120 + 9 + 90 + 9 + 30 + 15); time.sleep(0.25); shot(f"{OUT}/pack-4.png")
    p.click(*card(24 + 51 + 8 + 87 + 8 + 30, 120)); time.sleep(0.15); shot(f"{OUT}/pack-5.png")
    p.click(*card(200, 20)); time.sleep(0.1); p.write("x"); time.sleep(0.1)      # a click on the card leaves the keyboard in the field
    p.click(*card(CARD_W - 80, CRATE_H - 36)); time.sleep(0.5); shot(f"{OUT}/pack-6.png")
    check("x.tar.gz con el ratón", "x.tar.gz" in here(), here())   # the name was still selected
    # Outside the card, and escape, close it and make nothing.
    p.click(*row(0)); p.key(18, (CTRL, SHIFT)); time.sleep(0.2); p.click(*card(-60, 20)); time.sleep(0.1); shot(f"{OUT}/pack-7.png")
    p.key(18, (CTRL, SHIFT)); time.sleep(0.2); p.key(ESC); time.sleep(0.2); check("cancelar no hace nada", len(here()) == 4, here())
    # Taking apart the last one.
    p.click(*row(3)); time.sleep(0.1); p.key(18, (CTRL,)); time.sleep(0.6); shot(f"{OUT}/pack-8.png")
    check("sale «fotos (2)»", "fotos (2)" in here() and sorted(os.listdir(W + "/algo/fotos (2)")) == ["f0.txt", "f1.txt", "f2.txt", "mar"], here())
    p.key(44, (CTRL,)); time.sleep(0.5); check("deshacer lo tira", "fotos (2)" not in here(), here()); shot(f"{OUT}/pack-9.png")
    check("sigue vivo", a.poll() is None)
    p.key(16, (CTRL,)); time.sleep(0.3)
    if a.poll() is None: a.terminate()
    a.wait(3)
finally:
    k.terminate(); k.wait(5); shutil.rmtree(W)
print("TODO BIEN" if not bad else f"{bad} FALLOS"); print(open(OUT + "/pack.log").read()[-400:])
