#!/usr/bin/env python3
"""3D mock-up (mm) of the generic-parts build in PICO.md, one OBJ per part plus the assembly.

Writes into the output dir (default: this dir):  part_<name>.obj for every component at its real size
(origin at its lowest corner), handheld.obj (the outside only, what it looks like) and handheld_inside.obj (every part placed in the case), handheld.mtl (colours).
Run it, read the fit check it prints, open any .obj with Quick Look / Preview / Blender.

Dimensions: SRC says where each number comes from.  'datasheet' = the maker's document, 'listings' = what
sellers print (they disagree by a few mm between clones: measure the part you bought with calipers and edit PARTS),
'assumed' = nobody printed it, my guess.  The case itself is my design, not a part."""
import math, os, sys

# ---- part sizes: (x, y, z) in mm, as the part lies on a table --------------------------------------------
PARTS = {
  # name: (x, y, z, source)
  "pico2":    (51.0, 21.0, 1.0,  "datasheet: Raspberry Pi Pico 2 datasheet, 51 x 21 mm, 1 mm PCB; with the USB socket 3.9 mm (Mouser)"),
  "tft24":    (72.26, 43.0, 3.85, "listings: 2.4in ILI9341 SPI module 43 x 72.26 x 3.85 (smart-prototyping); LCD Wiki 77.18 x 42.72 counts the pin header; active area 48.96 x 36.72 (LCD Wiki)"),
  "stick":    (26.0, 34.0, 32.0, "datasheet+listings: KY-023 PS2 stick module 34 x 26 x 32 (Mantech datasheet; others 27-32 high, 34-40 long). Split body/shaft/cap is assumed"),
  "ads1115":  (28.0, 17.0, 3.0,  "listings: 28 x 16-18 mm (clones vary 25-28 long); height assumed (PCB + chip + header base)"),
  "pam8403":  (21.0, 18.0, 3.4,  "listings: 21 x 18 x 3.4 (no volume pot)"),
  "speaker":  (28.0, 28.0, 6.0,  "listings: 28 mm round 8 ohm, 4-6 mm thick (allow 6)"),
  "tact":     (6.0, 6.0, 4.3,    "datasheet+listings: 6 x 6 x 4.3 mm tact switch (5 mm version exists)"),
  "tp4056":   (28.0, 17.0, 4.3,  "listings: USB-C TP4056 28 x 17 x 4.3 (micro-USB 27 x 17)"),
  "lipo":     (50.0, 34.0, 10.0, "listings: 103450 cell 50 x 34 x 10 (51 x 35 x 10 with margin); a 1000 mAh cell is often 6 mm thick: check the one you buy"),
  "ds3231":   (38.0, 22.0, 14.0, "listings: ZS-042 style 38 x 22 x 14 incl. coin-cell holder (optional part, not in the assembly)"),
}
CASE_W, CASE_H = 166.0, 78.0      # case outline, my design
WALL, PLATE, FLOOR = 2.0, 2.0, 2.0
STICK_CAP_BELOW = 22.0            # stick: cap starts this far above its PCB's underside (assumed split of the 32 mm)
SHELF_Z, SHELF_T = 12.0, 1.6      # shelf (perfboard) the Pico, ADC, amp, charger sit on; the cell and speaker go under it

# ---- tiny mesh kit ----------------------------------------------------------------------------------
def box(x0, y0, z0, x1, y1, z1):
    v = [(x0,y0,z0),(x1,y0,z0),(x1,y1,z0),(x0,y1,z0),(x0,y0,z1),(x1,y0,z1),(x1,y1,z1),(x0,y1,z1)]
    return v, [(0,3,2,1),(4,5,6,7),(0,1,5,4),(1,2,6,5),(2,3,7,6),(3,0,4,7)]
def cyl(cx, cy, z0, z1, r, n=32):
    v = [(cx+r*math.cos(2*math.pi*i/n), cy+r*math.sin(2*math.pi*i/n), z) for z in (z0, z1) for i in range(n)]
    f = [tuple(range(n-1,-1,-1)), tuple(range(n,2*n))] + [(i,(i+1)%n,n+(i+1)%n,n+i) for i in range(n)]
    return v, f
class Model:
    def __init__(s): s.items = []                         # (material, verts, faces)
    def add(s, mat, vf, at=(0,0,0)):
        v, f = vf; s.items.append((mat, [(a+at[0], b+at[1], c+at[2]) for a,b,c in v], f)); return s
    def bbox(s):
        p = [q for _, v, _ in s.items for q in v]
        return tuple(min(q[i] for q in p) for i in range(3)), tuple(max(q[i] for q in p) for i in range(3))
    def write(s, path):
        with open(path, "w") as o:
            o.write("mtllib handheld.mtl\n"); base = 1
            for i, (m, v, f) in enumerate(s.items):
                o.write(f"o p{i}\nusemtl {m}\n")
                for q in v: o.write("v %.3f %.3f %.3f\n" % q)
                for q in f: o.write("f " + " ".join(str(base+j) for j in q) + "\n")
                base += len(v)

# ---- the parts, each in its own corner-origin frame --------------------------------------------------
def part(name):
    X, Y, Z, _ = PARTS[name]; m = Model()
    if name == "pico2":
        m.add("pcb", box(0,0,0,X,Y,1.0))
        m.add("metal", box(-1.2,Y/2-4,1.0,5.5,Y/2+4,3.9))          # micro-USB socket, overhangs the short edge (assumed 8 x 3 mm)
        m.add("chip", box(18,Y/2-3.5,1.0,25,Y/2+3.5,1.9)); m.add("chip", box(30,3,1.0,34,7,1.8))
        m.add("pad", box(0,0,1.0,X,1.2,1.05)); m.add("pad", box(0,Y-1.2,1.0,X,Y,1.05))
    elif name == "tft24":
        m.add("pcb", box(0,0,0,X,Y,1.6))
        m.add("glass", box(6,0.8,1.6,X-0.5,Y-0.8,Z))              # glass outline assumed
        m.add("screen", box(X/2+3-24.48, Y/2-18.36, Z, X/2+3+24.48, Y/2+18.36, Z+0.05))   # active area 48.96 x 36.72
        m.add("pad", box(0.5,Y/2-12,0,3.5,Y/2+12,Z))              # flex / header end
    elif name == "stick":
        m.add("pcb", box(0,0,0,X,Y,1.6))
        m.add("metal", box(X/2-8.5,Y/2-8.5,1.6,X/2+8.5,Y/2+8.5,15))   # the stick body (assumed 17 mm square)
        m.add("stick", cyl(X/2,Y/2,15,STICK_CAP_BELOW,3.5)); m.add("cap", cyl(X/2,Y/2,STICK_CAP_BELOW,Z,7.5))
        m.add("pad", box(2,0,0,X-2,2.5,-0.0+1.6))
    elif name in ("ads1115","pam8403","tp4056","ds3231"):
        m.add("pcb", box(0,0,0,X,Y,1.6))
        m.add("chip", box(X*0.4,Y*0.3,1.6,X*0.6,Y*0.7,Z))
        if name == "ds3231": m.add("metal", cyl(X*0.7,Y/2,1.6,Z,10))   # coin cell holder
        if name == "tp4056": m.add("metal", box(-1.5,Y/2-4.5,1.6,5,Y/2+4.5,Z))   # USB-C socket
    elif name == "speaker":
        m.add("metal", cyl(X/2,Y/2,0,Z,X/2)); m.add("cap", cyl(X/2,Y/2,Z,Z+0.01,X/2-3))
    elif name == "tact":
        m.add("metal", box(0,0,0,X,Y,3.3)); m.add("btn", cyl(X/2,Y/2,3.3,Z,1.75))
    elif name == "lipo":
        m.add("lipo", box(0,0,0,X,Y,Z))
    return m

# ---- the assembly -----------------------------------------------------------------------------------
# Ergonomic figures the layout is built from (see ERGO.md for sources): max grip diameter 43 mm (5th pct female)
# - 59 mm (95th pct male); thumb length 40-58 mm; comfortable thumb-tap radius about 41 mm; hand breadth 69-95 mm.
GRIP_OUT, GRIP_LEN = 12.0, 66.0     # rear grips: how far they bulge behind the floor, and their length along y
GRIP_W = 34.0                       # their width along x (an oval, 1:1.25 like the handle studies)
T = FLOOR + STICK_CAP_BELOW         # plate top sits at the stick caps' underside
top = T - PLATE                     # underside of the top plate
asm = Model(); placed = []          # placed: (name, (x0,y0,z0), (x1,y1,z1))
def raw(mat, vf): asm.items.append((mat,) + vf)
def put(name, x, y, z, rot=False):
    X, Y, Z, _ = PARTS[name]
    for mat, v, f in part(name).items:
        if rot: v = [(Y-b, a, c) for a, b, c in v]     # turn 90 degrees about z (x,y -> Y-y,x)
        raw(mat, ([(a+x, b+y, c+z) for a, b, c in v], f))
    if rot: X, Y = Y, X
    placed.append((name, (x,y,z), (x+X,y+Y,z+Z)))
def gripprism(cx, n=28):
    """oval rear grip along y: ellipse in x-z, half below the floor plane"""
    a, b = GRIP_W/2, GRIP_OUT + FLOOR
    ring = [(cx + a*math.cos(math.pi*i/(n-1)), FLOOR - b*math.sin(math.pi*i/(n-1))) for i in range(n)]   # the lower half
    y0, y1 = (CASE_H-GRIP_LEN)/2, (CASE_H+GRIP_LEN)/2
    v = [(x, y, z) for y in (y0, y1) for x, z in ring]
    f = [tuple(range(n-1,-1,-1)), tuple(range(n,2*n))] + [(i,i+1,n+i+1,n+i) for i in range(n-1)]
    return v, f
# case: floor, walls, top plate with the screen window; the top wall is notched where the shoulder levers go
SH_Z0, SH_Z1 = T-5.0, T-1.0
LEV = ((8.0, 44.0), (CASE_W-44.0, CASE_W-8.0))
c = Model()
c.add("shell", box(0,0,0,CASE_W,CASE_H,FLOOR))
c.add("shell", box(0,0,FLOOR,CASE_W,WALL,T)); c.add("shell", box(0,WALL,FLOOR,WALL,CASE_H-WALL,T))
c.add("shell", box(CASE_W-WALL,WALL,FLOOR,CASE_W,CASE_H-WALL,T))
c.add("shell", box(0,CASE_H-WALL,FLOOR,CASE_W,CASE_H,SH_Z0-0.5))              # top wall, low part
xs = [0.0] + [v for l in LEV for v in l] + [CASE_W]                              # high part, with gaps for the levers
for x0, x1 in ((xs[0], xs[1]), (xs[2], xs[3]), (xs[4], xs[5])):
    c.add("shell", box(x0,CASE_H-WALL,SH_Z0-0.5,x1,CASE_H,T))
sx, sy = CASE_W/2, CASE_H/2 + 1.0                    # screen centre
tx, ty, tz = sx-PARTS["tft24"][0]/2, sy-PARTS["tft24"][1]/2, top-PARTS["tft24"][2]
ax, ay = tx + PARTS["tft24"][0]/2 + 3, ty + PARTS["tft24"][1]/2                # centre of the active area
wx0, wx1, wy0, wy1 = ax-24.48, ax+24.48, ay-18.36, ay+18.36
# (the top plate is left off: handheld_inside.obj is the case open, so every part can be seen)
for mat, v, f in c.items: raw(mat, (v, f))
for cx in (GRIP_W/2, CASE_W-GRIP_W/2): raw("shell", gripprism(cx))
put("tft24", tx, ty, tz)
# sticks, turned so they are 34 wide x 26 tall: left one up high, right one low (the Xbox stagger)
put("stick", 3, CASE_H-WALL-1-26, FLOOR, rot=True)
put("stick", CASE_W-3-34, 4, FLOOR, rot=True)
LSX, LSY = 3+17, CASE_H-WALL-1-26+13               # left stick centre (20, 49+13)
RSX, RSY = CASE_W-3-17, 4+13                       # right stick centre
# shelf in the middle bay; cell and speaker under it
bx0, bx1 = 40.0, CASE_W-38.0
raw("pcb", (box(bx0,3.5,SHELF_Z,bx1,CASE_H-3.5,SHELF_Z+SHELF_T)[0], box(0,0,0,1,1,1)[1]))
placed.append(("shelf", (bx0,3.5,SHELF_Z), (bx1,CASE_H-3.5,SHELF_Z+SHELF_T)))
z1 = SHELF_Z + SHELF_T
put("lipo", 42, 6, FLOOR); put("speaker", 42, 42, FLOOR)
put("pico2", 41, 6, z1)                                        # soldered flat by its castellated edge pads
put("tp4056", 41, 30, z1); put("ads1115", 72, 30, z1); put("pam8403", 41, 48, z1)
# buttons.  Every cluster is placed so its farthest key is within the thumb's comfortable tap radius of the stick
R = 10.0
btns = [(20-R+0.5,31.0),(20+R-0.5,31.0),(20,31.0-R+0.5),(20,31.0+R-0.5)]                 # D-pad
fcx, fcy = RSX, RSY + 31.0                                                              # A B X Y
btns += [(fcx-R,fcy),(fcx+R,fcy),(fcx,fcy-R),(fcx,fcy+R)]
btns += [(42.0, 56.0), (CASE_W-42.0, 56.0), (sx, 8.0)]                                  # select (view) / start (menu) at the top inner side of each stick, home at the bottom centre
for i, (bx, by) in enumerate(btns):
    put("tact", bx-3, by-3, top-PARTS["tact"][2])
    pass                                               # the caps belong to the plate: see handheld.obj
# shoulder levers on the top edge, hinged at the outer end, each pressing a tact switch under its free end
for (l0, l1), tx0 in zip(LEV, (40.0, CASE_W-46.0)):
    raw("btn", (box(l0,CASE_H-WALL-6.5,SH_Z0,l1,CASE_H+1.5,SH_Z1)[0], box(0,0,0,1,1,1)[1]))
    put("tact", tx0, CASE_H-WALL-8.5, SH_Z0-PARTS["tact"][2])
# triggers LT / RT: levers on the back of each grip at its top end, behind the L / R levers (their tact switches sit
# inside the grip, which this mock-up draws solid)
for cx in (GRIP_W/2, CASE_W-GRIP_W/2):
    raw("btn", (box(cx-8,CASE_H-18.0,-GRIP_OUT-2.5,cx+8,CASE_H+4.0,-GRIP_OUT+5.0)[0], box(0,0,0,1,1,1)[1]))
    put("tact", cx-3, CASE_H-14.0, -GRIP_OUT+3.0)
def dist(a, b): return math.hypot(a[0]-b[0], a[1]-b[1])
reach = {"left stick -> D-pad": max(dist((LSX,LSY), b) for b in btns[:4]),
         "right stick -> ABXY": max(dist((RSX,RSY), b) for b in btns[4:8])}

# ---- fit check --------------------------------------------------------------------------------------
def overlap(a, b):
    return all(min(a[2][i], b[2][i]) - max(a[1][i], b[1][i]) > 0.05 for i in range(3))
bad = [(a[0], b[0]) for i, a in enumerate(placed) for b in placed[i+1:] if overlap(a, b)]
inside = [p[0] for p in placed if p[0] not in ("shelf",) and (p[1][0] < WALL-0.01 or p[2][0] > CASE_W-WALL+0.01 or p[1][1] < WALL-0.01 or p[2][1] > CASE_H-WALL+0.01)]
print(f"case {CASE_W:.0f} x {CASE_H:.0f} x {T:.1f} mm; stick caps to {FLOOR+PARTS['stick'][2]:.1f} mm, rear grips {GRIP_OUT:.0f} mm below the floor")
print("overlaps :", bad or "none"); print("outside walls:", inside or "none")
print(f"rear grips: {T+GRIP_OUT:.0f} mm front-to-back (max comfortable grip 43 mm at the 5th pct female, 59 at the 95th male), {GRIP_W:.0f} mm wide, {GRIP_LEN:.0f} mm long")
print("thumb reach from the stick (limit ~41 mm comfortable, thumb 40-58 mm):", {k: round(v,1) for k, v in reach.items()})
print(f"stick centre spacing {RSX-LSX:.0f} mm (Xbox pad about 83, approximate)")
print(f"screen module underside z={tz:.2f}, plate underside z={top:.2f}; shelf top z={z1:.2f}; "
      f"Pico USB top z={z1+3.9:.2f}; tallest shelf part under the screen {z1+4.3:.2f}")

# ---- plan view (SVG, 1 mm = 8 px) so the key positions can be read without a 3D viewer ------------------
def svg(path, k=8.0):
    X = lambda x: x*k + 40
    Y = lambda y: (CASE_H-y)*k + 40
    e = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{CASE_W*k+80}" height="{CASE_H*k+80}" font-family="Helvetica" font-size="12">',
         '<rect width="100%" height="100%" fill="#fff"/>',
         f'<rect x="{X(0)}" y="{Y(CASE_H)}" width="{CASE_W*k}" height="{CASE_H*k}" rx="10" fill="#e8e8ea" stroke="#333"/>']
    for cx in (GRIP_W/2, CASE_W-GRIP_W/2):               # grips (behind), dashed
        e.append(f'<rect x="{X(cx-GRIP_W/2)}" y="{Y((CASE_H+GRIP_LEN)/2)}" width="{GRIP_W*k}" height="{GRIP_LEN*k}" rx="30" fill="none" stroke="#999" stroke-dasharray="6"/>')
    e.append(f'<rect x="{X(wx0)}" y="{Y(wy1)}" width="{(wx1-wx0)*k}" height="{(wy1-wy0)*k}" fill="#7aa7e0" stroke="#333"/>')
    e.append(f'<text x="{X(sx)}" y="{Y(sy)}" text-anchor="middle">320x240 screen {wx1-wx0:.0f}x{wy1-wy0:.0f} mm</text>')
    for (cx, cy), n in (((LSX,LSY),"L stick"), ((RSX,RSY),"R stick")):
        e.append(f'<circle cx="{X(cx)}" cy="{Y(cy)}" r="{41*k}" fill="none" stroke="#c33" stroke-dasharray="4"/>')   # 41 mm thumb radius
        e.append(f'<circle cx="{X(cx)}" cy="{Y(cy)}" r="{7.5*k}" fill="#222"/><text x="{X(cx)}" y="{Y(cy)+4}" fill="#fff" text-anchor="middle">{n}</text>')
    e.append(f'<rect x="{X(20-14)}" y="{Y(31+3.5)}" width="{28*k}" height="{7*k}" fill="#d55"/><rect x="{X(20-3.5)}" y="{Y(31+14)}" width="{7*k}" height="{28*k}" fill="#d55"/>')
    for (bx, by), n in zip(btns[4:], ["X","B","A","Y","SELECT","START","HOME"]):
        e.append(f'<circle cx="{X(bx)}" cy="{Y(by)}" r="{4.2*k}" fill="#d55"/><text x="{X(bx)}" y="{Y(by)+4}" text-anchor="middle">{n}</text>')
    for (l0, l1), n in zip(LEV, ("L","R")):
        e.append(f'<rect x="{X(l0)}" y="{Y(CASE_H+1.5)}" width="{(l1-l0)*k}" height="{8*k}" fill="#d55"/><text x="{X((l0+l1)/2)}" y="{Y(CASE_H-3)}" text-anchor="middle">{n} (top edge)</text>')
    for cx, n in ((GRIP_W/2, "LT"), (CASE_W-GRIP_W/2, "RT")):
        e.append(f'<rect x="{X(cx-8)}" y="{Y(CASE_H-6)}" width="{16*k}" height="{10*k}" fill="none" stroke="#d55" stroke-dasharray="5"/><text x="{X(cx)}" y="{Y(CASE_H-11)+4}" text-anchor="middle">{n} (back)</text>')
    e.append(f'<text x="40" y="24">{CASE_W:.0f} x {CASE_H:.0f} mm, plan view. red dashes: 41 mm thumb radius around each stick; grey dashes: rear grips</text></svg>')
    open(path, "w").write("\n".join(e))
# ---- the outside only: what it looks like in the hand (handheld.obj); the parts inside are handheld_inside.obj -------
def rr(x0, y0, x1, y1, r, n=10):
    pts = []
    for cx, cy, a0 in ((x1-r,y1-r,0),(x0+r,y1-r,90),(x0+r,y0+r,180),(x1-r,y0+r,270)):
        pts += [(cx+r*math.cos(math.radians(a0+90*i/n)), cy+r*math.sin(math.radians(a0+90*i/n))) for i in range(n+1)]
    return pts
def prism(poly, z0, z1):
    n = len(poly); v = [(x,y,z0) for x,y in poly] + [(x,y,z1) for x,y in poly]
    f = [tuple(range(n-1,-1,-1)), tuple(range(n,2*n))] + [(i,(i+1)%n,n+(i+1)%n,n+i) for i in range(n)]
    return v, f
ext = Model()
ext.add("shell", prism(rr(0,0,CASE_W,CASE_H,16), 0, T-2))                      # the body: rounded corners
ext.add("face",  prism(rr(1.0,1.0,CASE_W-1.0,CASE_H-1.0,15), T-2, T))          # dark face plate
for cx in (GRIP_W/2, CASE_W-GRIP_W/2): ext.add("shell", gripprism(cx))          # rear grips
ext.add("glass", box(wx0-4,wy0-4,T,wx1+4,wy1+4,T+0.3)); ext.add("screen", box(wx0,wy0,T+0.3,wx1,wy1,T+0.45))
for (cx, cy) in ((LSX,LSY),(RSX,RSY)):                                          # sticks: ring + cap
    ext.add("ring", cyl(cx,cy,T,T+1.5,10.5)); ext.add("cap", cyl(cx,cy,T,T+10,7.5))
ext.add("dpad", box(20-14,31-3.5,T,20+14,31+3.5,T+2.0)); ext.add("dpad", box(20-3.5,31-14,T,20+3.5,31+14,T+2.0))
for (bx, by), mat in zip(btns[4:8], ("fb_x","fb_b","fb_a","fb_y")): ext.add(mat, cyl(bx,by,T,T+2.8,4.6))   # X B A Y, Xbox colours
for bx, by in btns[8:]: ext.add("small", cyl(bx,by,T,T+1.4,3.4))              # select, start, home
for l0, l1 in LEV: ext.add("face", box(l0,CASE_H-9,T-8,l1,CASE_H+2.5,T-1))      # bumpers L / R on the top edge
for cx in (GRIP_W/2, CASE_W-GRIP_W/2): ext.add("face", box(cx-8,CASE_H-18.0,-GRIP_OUT-2.5,cx+8,CASE_H+4.0,-GRIP_OUT+5.0))  # triggers LT / RT

# ---- write --------------------------------------------------------------------------------------------
out = sys.argv[1] if len(sys.argv) > 1 else "."; os.makedirs(out, exist_ok=True)
mats = {"shell":(.80,.80,.82),"pcb":(.10,.40,.18),"screen":(.15,.45,.85),"glass":(.07,.07,.12),"chip":(.05,.05,.05),
        "pad":(.85,.70,.20),"metal":(.60,.60,.64),"stick":(.15,.15,.15),"cap":(.08,.08,.08),"btn":(.85,.20,.20),"lipo":(.75,.60,.15),"face":(.16,.16,.18),"ring":(.30,.30,.32),"dpad":(.10,.10,.11),"small":(.55,.55,.58),"fb_x":(.15,.35,.85),"fb_b":(.85,.15,.15),"fb_a":(.20,.70,.25),"fb_y":(.95,.80,.10)}
with open(os.path.join(out, "handheld.mtl"), "w") as m:
    for k, col in mats.items(): m.write(f"newmtl {k}\nKd {col[0]} {col[1]} {col[2]}\nKa 0.2 0.2 0.2\n\n")
for n in PARTS: part(n).write(os.path.join(out, f"part_{n}.obj"))
asm.write(os.path.join(out, "handheld_inside.obj")); ext.write(os.path.join(out, "handheld.obj"))
with open(os.path.join(out, "PARTS.md"), "w") as o:
    o.write("| part | x | y | z (mm) | source |\n|---|---|---|---|---|\n")
    for n, (x, y, z, s) in PARTS.items(): o.write(f"| {n} | {x} | {y} | {z} | {s} |\n")
svg(os.path.join(out, "plan.svg")); print("wrote", out)
