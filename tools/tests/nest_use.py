"""A bit of everything with the mouse and the keyboard in a real window. The pictures tell how it went."""
import sys, os, time
sys.path.insert(0, os.path.dirname(__file__))
from nest import *
S = os.environ.get("PRUEBAS", "/tmp/explorer-pruebas")
OUT = os.environ["NEST"]
X0, Y0 = 50, 64            # where the window's contents start
SIDE, BAR, HEAD, ROW = 212, 56, 32, 30
row = lambda n: (X0 + SIDE + 120, Y0 + BAR + HEAD + n * ROW + 15)
place = lambda n: (X0 + 60, Y0 + BAR + 10 + n * 32 + 16)
k = kwin()
try:
    a = app(f"{S}/bin/explorer", log="use.log")
    time.sleep(0.8)
    p = Pretend()
    def snap(name):
        time.sleep(0.25)
        shot(f"{OUT}/{name}.png")
        print(name, "vivo" if a.poll() is None else f"MUERTO {a.poll()}")
    # double click on Pictures
    p.click(*row(4), times=2); snap("a-dentro")
    # back with the mouse's side button, forward again, and back
    p.click(*row(9), code=0x113); snap("b-atras")
    p.click(*row(9), code=0x114); snap("c-adelante")
    # right click
    p.click(*row(0), code=0x111); p.move(row(0)[0] + 60, row(0)[1] + 7 + 120 + 9 + 30 + 15); snap("d-menu")
    # choose "cortar" (sixth entry: 7 + 120 + 9 + 30 + 15)
    x, y = row(0)
    p.click(x + 60, y + 7 + 120 + 9 + 30 + 15); snap("e-cortado")
    # go to Documents from the side and paste
    p.click(*place(3)); time.sleep(0.2)
    p.key(47, (CTRL,)); snap("f-pegado")
    # undo
    p.key(44, (CTRL,)); snap("g-deshecho")
    # typing filters
    p.write("fac"); snap("h-filtro")
    p.key(ESC); time.sleep(0.1)
    # rename with F2
    p.click(*row(2)); p.key(60); time.sleep(0.1); p.write("apuntes"); snap("i-renombrando")
    p.key(ENTER); snap("j-renombrado")
    # path by hand
    p.key(38, (CTRL,)); time.sleep(0.1); p.write("~/Projects/latido"); p.key(ENTER); snap("k-ruta")
    # maximise with a double click on the title
    p.click(640, 50, times=2); time.sleep(0.5); snap("l-maximizada")
    a.terminate(); a.wait(3)
finally:
    k.terminate(); k.wait(5)
print(open(os.environ["NEST"] + "/use.log").read()[-1500:])
