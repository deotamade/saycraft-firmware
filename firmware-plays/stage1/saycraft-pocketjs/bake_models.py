"""Bake indexed, outward-facing solids for the SayCraft RGB565 renderer."""
import math
import sys
from pathlib import Path

PAINT = 0x1000000
GLASS = 0x26557a
INK = 0x202036
GOLD = 0xffb631
CREAM = 0xfff1cc
vertices, faces, models = [], [], []


def solid(rings, color):
    """Connect convex cross sections and wind triangles away from the center."""
    points = sum(rings, [])
    base = len(vertices)
    vertices.extend(points)
    center = [sum(axis)/len(points) for axis in zip(*points)]

    def triangle(i, j, k):
        a, b, c = points[i], points[j], points[k]
        u = [x-y for x, y in zip(b, a)]
        v = [x-y for x, y in zip(c, a)]
        normal = [u[d-2]*v[d-1]-u[d-1]*v[d-2] for d in range(3)]
        if sum((a[d]-center[d])*normal[d] for d in range(3)) < 0:
            j, k = k, j
        faces.append((base+i, base+j, base+k, color))

    n = len(rings[0])
    for offset in (0, len(points)-n):
        for i in range(1, n-1):
            triangle(offset, offset+i, offset+i+1)
    for offset in range(0, len(points)-n, n):
        for i in range(n):
            a, b = offset+i, offset+(i+1)%n
            triangle(a, b, a+n)
            triangle(b, b+n, a+n)


def lathe(x, y, z, rx, ry, rz, color, profile, sides=8, axis='y', lean=0):
    def point(h, r, angle):
        a, b = r*math.cos(angle), r*math.sin(angle)
        u, v, w = {'x': (h, a, b), 'y': (a, h, b), 'z': (a, b, h)}[axis]
        return x+rx*u+lean*h, y+ry*v, z+rz*w
    solid([[point(h, r, i*math.tau/sides) for i in range(sides)] for h, r in profile], color)


def decal(points, color):
    """Outward-facing stripe or highlight with four corners."""
    base = len(vertices)
    vertices.extend(points)
    faces.extend([(base,base+1,base+2,color), (base,base+2,base+3,color)])


def disc(x, y, z, rx, ry, color, sides, side=0):
    """Exterior details on wheels and faces only need the visible cap."""
    base = len(vertices)
    for i in range(sides):
        a = rx*math.cos(math.tau*i/sides)
        b = ry*math.sin(math.tau*i/sides)
        vertices.append((x, y+a, z+b*side) if side else (x+a, y-b, z))
    for i in range(1, sides-1):
        faces.append((base, base+i, base+i+1, color))


def box(x, y, z, w, h, d, color):
    solid([[(x+a*w/2, y+b*h/2, z+c*d/2) for a, b in [(-1,-1),(1,-1),(1,1),(-1,1)]]
           for c in (-1, 1)], color)


def finish(name):
    assert len(vertices) <= 384 and len(faces) <= 512, name
    # Normalize the longest extent and center the model for a shared camera.
    bounds = [(min(axis), max(axis)) for axis in zip(*vertices)]
    size = max(b-a for a, b in bounds)
    coords = [tuple((v-(a+b)/2)/size for v,(a,b) in zip(p,bounds)) for p in vertices]
    models.append((name, coords, faces.copy()))
    vertices.clear()
    faces.clear()


tube = [(-1,1),(1,1)]
round_body = [(-1,.38),(-.45,.94),(.35,1),(1,.45)]

# A wedge nose, wide shoulders, inset canopy and contrasting rocker panels.
solid([[(-w*.84,-.29,z),(w*.84,-.29,z),(w,-.19,z),(w,top-.06,z),
        (w*.79,top,z),(-w*.79,top,z),(-w,top-.06,z),(-w,-.19,z)]
       for z,w,top in [(-1,.41,-.055),(-.74,.53,.055),(.56,.55,.135),(.97,.49,.105)]], PAINT)
solid([[(-w,y,z),(w,y,z),(w*.76,y+h,z),(-w*.76,y+h,z)]
       for z,w,y,h in [(-.51,.406,.02,.025),(-.12,.414,.04,.30),(.36,.413,.05,.29),(.78,.38,.06,.08)]], GLASS)
box(0,.346,.13,.65,.037,.52,PAINT)
box(0,-.205,-1.01,.50,.11,.025,INK)
box(0,-.302,-.94,.91,.038,.18,INK)
box(0,.20,.89,1.05,.045,.145,INK)
for s in (-1,1):
    x = s*.066
    for z0,y0,z1,y1 in [(-1,-.048,-.74,.062),(-.74,.062,-.465,.079),
                         (-.13,.371,.39,.371),(.756,.13,.962,.114)]:
        decal([(x-.031,y0,z0),(x-.031,y1,z1),(x+.031,y1,z1),(x+.031,y0,z0)],CREAM)
    box(s*.318,-.117,-1.005,.176,.054,.022,0xfffee6)
    box(s*.306,.01,.977,.276,.055,.02,0xff3548)
    box(s*.31,.144,.89,.048,.12,.08,INK)
    box(s*.53,-.223,0,.055,.08,.77,INK)
    box(s*.48,.146,-.285,.15,.064,.125,PAINT)
    # Tapered side air intake behind each door.
    intake = [(s*.548,-.158,.13),(s*.548,-.042,.295),(s*.551,-.026,.393),(s*.551,-.158,.326)]
    decal(intake if s > 0 else intake[::-1], INK)
    for z in (-.626,.622):
        lathe(s*.50,-.215,z,.085,.224,.224,INK,tube,10,'x')
        disc(s*.59,-.215,z,.149,.149,0xcad6ed,10,s)
        disc(s*.595,-.215,z,.096,.096,INK,8,s)
        disc(s*.60,-.215,z,.04,.04,GOLD,6,s)
decal([(-.226,.102,-.444),(-.103,.313,-.158),(-.041,.313,-.158),(-.155,.102,-.444)],0x75badb)
finish('roadster')

lathe(0,-.68,0,.34,.27,.34,0xc45737,[(-1,.72),(1,1)],10)
lathe(0,-.43,0,.37,.058,.37,0xff9860,tube,10)
lathe(0,-.37,0,.31,.01,.31,0x4b2b37,tube)
lathe(0,.055,0,.035,.44,.035,0x329663,tube,6)
for s in (-1,1):
    lathe(.215*s,.012,0,.172,.305,.095,0x56bc6a if s>0 else 0x199574,
          [(-1,.04),(-.25,1),(.45,.69),(1,.025)],5,lean=.196*s)
for i in range(6):
    a = math.tau*i/6
    r = .195
    lathe(r*math.cos(a),.615+(i%2)*.07,r*math.sin(a),.19,.298,.19,
          PAINT if i%2 else 0x2000000,[(-1,.2),(-.32,1),(.54,.82),(1,.09)],6)
lathe(0,.654,0,.15,.178,.15,GOLD,round_body,6)
finish('tulip')

lathe(0,-.34,0,.44,.51,.40,PAINT,round_body)
lathe(0,.30,0,.68,.50,.54,PAINT,round_body,10)
lathe(0,-.36,-.26,.26,.34,.17,CREAM,round_body,6)
for s in (-1,1):
    lathe(s*.40,.75,-.04,.24,.30,.19,PAINT,[(-1,1),(1,.08)],5,lean=s*.057)
    lathe(s*.41,.766,-.142,.13,.17,.09,0xff948c,[(-1,1),(1,.04)],5,lean=s*.04)
    disc(s*.236,.315,-.53,.074,.099,INK,8)
    disc(s*.236-.02,.35,-.534,.022,.024,0xffffff,5)
    lathe(s*.097,.155,-.506,.135,.103,.065,CREAM,round_body,6)
    lathe(s*.245,-.786,-.243,.177,.106,.21,CREAM,round_body,6)
lathe(0,.207,-.58,.058,.04,.029,0x8a3645,tube,5,'z')
lathe(.492,-.402,.236,.125,.435,.125,PAINT,round_body,6,lean=.21)
finish('kitten')

box(0,-.32,0,1.36,1.04,1.17,0xffdfab)
solid([[(-.82,.15,z),(.82,.15,z),(0,.953,z)] for z in (-.73,.73)], PAINT)
solid([[(-.677,.145,z),(.677,.145,z),(0,.806,z)] for z in (-.742,-.726)], CREAM)
lathe(0,.408,-.75,.112,.112,.015,GLASS,tube,8,'z')
box(.441,.697,.30,.201,.62,.243,0xad5340)
box(.441,1.012,.30,.252,.095,.288,0x713938)
box(0,-.53,-.606,.32,.62,.067,0x34797c)
box(.09,-.54,-.65,.05,.05,.04,GOLD)
box(0,-.84,-.67,.51,.09,.31,0xb58369)
for s in (-1,1):
    for x,z in [(s*.439,-.607),(s*.693,0)]:
        side = z == 0
        def panel(w,h,d,col):
            box(x,-.292,z,d if side else w,h,w if side else d,col)
        panel(.321,.385,.061,0x683d43)
        panel(.254,.322,.073,0xffc347)
        panel(.034,.322,.08,CREAM)
        panel(.254,.035,.08,CREAM)
    box(s*.442,-.523,-.64,.371,.059,.143,PAINT)
finish('cottage')

box(0,-.28,0,1.4,.88,1.4,PAINT)
box(0,.241,0,1.5,.274,1.5,0x2000000)
box(0,-.151,0,1.515,1.168,.193,GOLD)
box(0,-.151,0,.193,1.169,1.515,GOLD)
for s in (-1,1):
    lathe(.27*s,.566,0,.285,.155,.13,GOLD,round_body,8,lean=.125*s)
lathe(0,.54,0,.153,.148,.143,0xffda64,round_body)
finish('gift')


def emit():
    print('/* Generated by bake_models.py. */')
    for name, coords, tris in models:
        print('static const js_3d_vec_t %s_v[] = {' % name)
        for p in coords:
            print('    {%.6ff,%.6ff,%.6ff},' % p)
        print('};\nstatic const js_3d_face_t %s_f[] = {' % name)
        for a,b,c,_ in tris:
            print('    {%d,%d,%d},' % (a,b,c))
        print('};\nstatic const uint32_t %s_colors[] = {' % name)
        print(','.join(hex(c) for _,_,_,c in tris))
        print('};')
    print('static const model_t models[] = {')
    for name, coords, tris in models:
        print('    {"%s",%s_v,%s_f,%s_colors,%d,%d},' % (name,name,name,name,len(coords),len(tris)))
    print('};')


if __name__ == '__main__':
    from contextlib import redirect_stdout
    with Path(sys.argv[1]).open('w') as output, redirect_stdout(output):
        emit()
