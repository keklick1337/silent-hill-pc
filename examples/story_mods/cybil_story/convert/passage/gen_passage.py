#!/usr/bin/env python3
"""Builds the service-gate passage of Cybil's story: three rooms of map2_s00 in an empty part of the map (z below
-250 m), made of the game's own rooms and yards and joined by doors as the game's rooms are:

  house_1  the gate house: the hall and the kitchen of Old Silent Hill's house on Levin Street (room 37) mirrored, so
           it is not the same house twice; its hall door is the service gate, its kitchen door the back door
  yard     a common court behind the houses: on the east the faces the gate house, the white house (its door is
           jammed), the blue-door house and the neighbour's (locked) show Ellroy Street, turned round to the yard,
           each door up its own steps; on the west the brown terrace of flats from up the street; plank fences at
           the ends with trees past them, a paved path, a tiled terrace in low brick walls before the gate house's
           steps, a patio with tables and chairs
  house_3  the blue-door house: room 37 as the game has it, laid out for other people; its hall door is the blue
           front door, its kitchen door the back door

The game's models are named, never copied: every piece is a world object drawn from the area's own model
("map_model", mirrored where the room is), placed where the game places it plus the room's offset. What the mod adds
(the ground round the yard, the fences, the terrace, the path) is low-poly geometry drawn with the game's own BG/
pictures, named in each material (no picture is in the files). The trees' leaves are the game's own sprites, given to
the cells as the area gives them to its trees ("glow" solids). Writes:

  convert/models/cybil_story/passage_<room>.glb   the added geometry
  maps/map2_s00/world_objects.json                 the passage's objects (CybilPassage*; the others are kept)
  maps/map2_s00/mod_collision.json                 floors, walls from the pieces' sides and the added geometry, leaves
  maps/map2_s00/mod_cameras.json                   the rooms' camera zones: the game's own of room 37, the yard's

It reads the import (a gamedata/ folder: maps/areas/THR.glb, maps/map2_s00/map.json and the pictures), so run it
with that:

  python3 -I gen_passage.py <gamedata>

and prints the doors for scripts/main.lua PASSAGE.
"""

import json
import math
import os
import struct
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
MOD = os.path.dirname(os.path.dirname(HERE))
OUT_MODELS = os.path.join(MOD, "convert", "models", "cybil_story")
MAP_DIR = os.path.join(MOD, "maps", "map2_s00")
STORY = "cybil_story:main"
AS_CYBIL = "cybil_story:as_cybil"

# Pictures: page, texel rectangle (x0, y0, x1, y1) of the 256 x 256 page, CLUT row (None: found by comparing the
# import's indexed and composed pictures).
T = {
    "grass": ("THR0001F", (0, 128, 32, 160), 1),
    "paving": ("THR0001F", (0, 192, 64, 256), 2),
    "fence": ("THR83GAF", (48, 0, 96, 96), 0),
    "brick": ("THR83GAF", (192, 212, 256, 240), 8),
    "tiles": ("THR83GAF", (192, 96, 224, 128), 7),
    "boards": ("THR02HMF", (0, 143, 46, 190), 1),
    # the panelled front door of room 37's hall, in its three rows (the middle one in a half with the knob and one
    # without)
    "door_low": ("THR02H2F", (208, 64, 240, 96), 4),
    "door_mid": ("THR02H2F", (176, 64, 208, 96), 4),
    "door_knob": ("THR02H2F", (144, 64, 176, 96), 4),
    "door_top": ("THR02H2F", (96, 96, 128, 128), 4),
}
# ---- reading the area ----------------------------------------------------------------------------------------------

class Area:
    """The library models of maps/areas/THR.glb and where each cell places them, in the game's frame (x, y down, z;
    metres). The file's frame is the game's turned 180 degrees about Z."""

    def __init__(self, path):
        b = open(path, "rb").read()
        n = struct.unpack("<I", b[12:16])[0]
        self.j = json.loads(b[20:20 + n])
        self.bin = b[20 + n + 8:]
        nodes = self.j["nodes"]
        self.lib, self.placed = {}, {}
        for r in self.j["scenes"][0]["nodes"]:
            cell = nodes[r]["name"]
            for c in nodes[r].get("children", []):
                nd = nodes[c]
                if nd["name"].endswith("/models"):
                    for k in nd.get("children", []):
                        self.lib.setdefault((cell, nodes[k]["name"]), k)
                elif "mesh" in nd:
                    self.placed.setdefault((cell, nd["name"]), []).append(nd.get("matrix"))

    def pose(self, cell, model, which):
        """(x, y, z, yaw degrees) of a placement of the model in the cell."""
        m = self.placed[(cell, model)][which]
        yaw = math.degrees(math.atan2(-m[8], m[0]))
        return (-m[12], -m[13], m[14], round(yaw, 3))

    def _acc(self, i):
        a = self.j["accessors"][i]
        v = self.j["bufferViews"][a["bufferView"]]
        comp = {"VEC3": 3, "VEC2": 2, "SCALAR": 1}[a["type"]]
        fmt = {5126: "f", 5123: "H", 5125: "I", 5121: "B"}[a["componentType"]]
        step = v.get("byteStride", struct.calcsize(fmt) * comp)
        base = v.get("byteOffset", 0) + a.get("byteOffset", 0)
        return [struct.unpack_from("<" + fmt * comp, self.bin, base + k * step) for k in range(a["count"])]

    def triangles(self, cell, model):
        """The model's triangles in its own space, game frame. A model the cell's library lacks (a tree of the area's
        shared library) has none here."""
        node = self.lib.get((cell, model))
        if node is None:
            return []
        out = []
        for p in self.j["meshes"][self.j["nodes"][node]["mesh"]]["primitives"]:
            pos = [(-x, -y, z) for x, y, z in self._acc(p["attributes"]["POSITION"])]
            idx = [i[0] for i in self._acc(p["indices"])] if "indices" in p else list(range(len(pos)))
            out += [tuple(pos[k] for k in idx[t:t + 3]) for t in range(0, len(idx) - 2, 3)]
        return out


def turned(p, yaw, at):
    """p (game frame, own space) turned by yaw (degrees, as a world object's rotation) and moved to `at`."""
    s, c = math.sin(math.radians(yaw)), math.cos(math.radians(yaw))
    x, y, z = p
    return (c * x + s * z + at[0], y + at[1], -s * x + c * z + at[2])


def sides(tris, yaw, at, mirror=False, step=0.3):
    """The footprints of the faces that stand on the floor (below `step`) and reach above a step: the piece's walls.
    `mirror`: the piece is drawn mirrored across its own x axis."""
    out = []
    for tri in tris:
        w = [turned((-p[0], p[1], p[2]) if mirror else p, yaw, at) for p in tri]
        top, bottom = -min(p[1] for p in w), -max(p[1] for p in w)
        if top - bottom < 0.5 or bottom > step or top < 0.5:
            continue
        pts = sorted({(round(p[0], 2), round(p[2], 2)) for p in w})
        if math.dist(pts[0], pts[-1]) >= 0.15:
            out.append((pts[0], pts[-1]))
    return out


def merged(segments):
    """Segments on one line that touch or overlap become one."""
    lines = {}
    for a, b in segments:
        ang = math.atan2(b[1] - a[1], b[0] - a[0]) % math.pi
        key_ang = round(ang / 0.02)
        nx, nz = -math.sin(ang), math.cos(ang)
        off = round((a[0] * nx + a[1] * nz) / 0.05)
        dx, dz = math.cos(ang), math.sin(ang)
        ta, tb = sorted((a[0] * dx + a[1] * dz, b[0] * dx + b[1] * dz))
        lines.setdefault((key_ang, off), []).append((ta, tb, ang, a, b))
    out = []
    for spans in lines.values():
        spans.sort()
        ang = spans[0][2]
        dx, dz = math.cos(ang), math.sin(ang)
        nx, nz = -dz, dx
        off = spans[0][3][0] * nx + spans[0][3][1] * nz
        cur = [spans[0][0], spans[0][1]]
        groups = []
        for ta, tb, *_ in spans[1:]:
            if ta <= cur[1] + 0.06:
                cur[1] = max(cur[1], tb)
            else:
                groups.append(cur)
                cur = [ta, tb]
        groups.append(cur)
        for ta, tb in groups:
            out.append(((round(ta * dx + off * nx, 2), round(ta * dz + off * nz, 2)),
                        (round(tb * dx + off * nx, 2), round(tb * dz + off * nz, 2))))
    return out


# ---- the mod's own geometry ----------------------------------------------------------------------------------------

def palette_of(gamedata, page, rect):
    """The CLUT row the composed picture uses inside `rect`: the one whose colours match it best."""
    tim = json.load(open(os.path.join(gamedata, "convert", "textures", "BG", page + ".tim.json")))
    indexed = Image.open(os.path.join(gamedata, "convert", "indexed", "BG", page + ".png"))
    composed = Image.open(os.path.join(gamedata, "convert", "textures", "BG", page + ".png")).convert("RGB")
    ip, cp = indexed.load(), composed.load()
    best, best_err = 0, None
    for row, words in enumerate(tim["palettes"]):
        colours = []
        for w in words:
            v = int(w, 16)
            colours.append(((v & 31) << 3, ((v >> 5) & 31) << 3, ((v >> 10) & 31) << 3))
        err = 0
        for y in range(rect[1], rect[3], 2):
            for x in range(rect[0], rect[2], 2):
                c = colours[ip[x, y] % len(colours)]
                d = cp[x, y]
                err += abs(c[0] - d[0]) + abs(c[1] - d[1]) + abs(c[2] - d[2])
        if best_err is None or err < best_err:
            best, best_err = row, err
    return best


class Mesh:
    """Triangles by picture, in the game's frame (x, y down, z; metres)."""

    def __init__(self):
        self.parts = {}

    def quad(self, tex, a, b, c, d):
        """a bottom left, b bottom right, c top right, d top left of the picture."""
        r = T[tex][1]
        u0, v0, u1, v1 = ((r[0] + 0.5) / 256, (r[1] + 0.5) / 256, (r[2] - 0.5) / 256, (r[3] - 0.5) / 256)
        corners = [(a, (u0, v1)), (b, (u1, v1)), (c, (u1, v0)), (d, (u0, v0))]
        ux, uy, uz = (b[i] - a[i] for i in range(3))
        vx, vy, vz = (d[i] - a[i] for i in range(3))
        n = (uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx)
        ln = math.sqrt(sum(k * k for k in n)) or 1.0
        pos, nor, uvs = self.parts.setdefault(tex, ([], [], []))
        for i in (0, 1, 2, 0, 2, 3):
            pos.append(corners[i][0])
            nor.append(tuple(k / ln for k in n))
            uvs.append(corners[i][1])

    def wall(self, tex, x0, z0, x1, z1, y0=0.0, y1=3.0, tile=1.5, rows=1):
        """A vertical wall from (x0, z0) to (x1, z1), heights up from y0 to y1, in tiles of one picture each."""
        n = max(1, round(math.hypot(x1 - x0, z1 - z0) / tile))
        for i in range(n):
            ax, az = x0 + (x1 - x0) * i / n, z0 + (z1 - z0) * i / n
            bx, bz = x0 + (x1 - x0) * (i + 1) / n, z0 + (z1 - z0) * (i + 1) / n
            for k in range(rows):
                ya, yb = y0 + (y1 - y0) * k / rows, y0 + (y1 - y0) * (k + 1) / rows
                self.quad(tex, (ax, -ya, az), (bx, -ya, bz), (bx, -yb, bz), (ax, -yb, az))

    def panel(self, tex, x0, z0, x1, z1, y0, y1, normal):
        """A picture (a door, a window) just off a wall, toward `normal` (nx, nz)."""
        ox, oz = normal[0] * 0.03, normal[1] * 0.03
        self.quad(tex, (x0 + ox, -y0, z0 + oz), (x1 + ox, -y0, z1 + oz), (x1 + ox, -y1, z1 + oz),
                  (x0 + ox, -y1, z0 + oz))

    def flat(self, tex, x0, z0, x1, z1, y=0.0, tile=2.0):
        nx, nz = max(1, round((x1 - x0) / tile)), max(1, round((z1 - z0) / tile))
        for i in range(nx):
            for k in range(nz):
                ax, bx = x0 + (x1 - x0) * i / nx, x0 + (x1 - x0) * (i + 1) / nx
                az, bz = z0 + (z1 - z0) * k / nz, z0 + (z1 - z0) * (k + 1) / nz
                self.quad(tex, (ax, -y, az), (bx, -y, az), (bx, -y, bz), (ax, -y, bz))

    def fence(self, x0, z0, x1, z1, h=1.8):
        """A plank fence, both faces."""
        n = max(1, round(math.hypot(x1 - x0, z1 - z0) / 2.0))
        for i in range(n):
            ax, az = x0 + (x1 - x0) * i / n, z0 + (z1 - z0) * i / n
            bx, bz = x0 + (x1 - x0) * (i + 1) / n, z0 + (z1 - z0) * (i + 1) / n
            tex, top = "fence", h
            self.quad(tex, (ax, 0, az), (bx, 0, bz), (bx, -top, bz), (ax, -top, az))
            self.quad(tex, (bx, 0, bz), (ax, 0, az), (ax, -top, az), (bx, -top, bz))

    def triangles(self):
        return sum(len(p[0]) for p in self.parts.values()) // 3


def picture_files(gamedata):
    """(page, CLUT row) -> the import's composed picture of that row, as the areas' own materials name it."""
    out = {}
    areas = os.path.join(gamedata, "maps", "areas")
    for name in sorted(os.listdir(areas)):
        if not name.endswith(".glb"):
            continue
        b = open(os.path.join(areas, name), "rb").read()
        n = struct.unpack("<I", b[12:16])[0]
        for m in json.loads(b[20:20 + n]).get("materials", []):
            e = m.get("extras") or {}
            if e.get("tim") and e.get("png"):
                out.setdefault((e["tim"], e.get("palette", 0)), e["png"])
    return out


def write_glb(path, mesh, origin, palettes, pictures):
    """The mesh relative to `origin` (x, z), in the file's frame: the game's turned 180 degrees about Z."""
    ox, oz = origin
    bin_parts, views, accessors, primitives, materials = [], [], [], [], []
    offset = 0

    def add(data, target):
        nonlocal offset
        while len(data) % 4:
            data += b"\0"
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(data), "target": target})
        bin_parts.append(data)
        offset += len(data)
        return len(views) - 1

    for tex, (pos, nor, uvs) in sorted(mesh.parts.items()):
        p = [(-(x - ox), -y, z - oz) for x, y, z in pos]
        n = [(-x, -y, z) for x, y, z in nor]
        pv = add(b"".join(struct.pack("<3f", *v) for v in p), 34962)
        nv = add(b"".join(struct.pack("<3f", *v) for v in n), 34962)
        tv = add(b"".join(struct.pack("<2f", *v) for v in uvs), 34962)
        lo = [min(v[i] for v in p) for i in range(3)]
        hi = [max(v[i] for v in p) for i in range(3)]
        accessors.append({"bufferView": pv, "componentType": 5126, "count": len(p), "type": "VEC3", "min": lo,
                          "max": hi})
        accessors.append({"bufferView": nv, "componentType": 5126, "count": len(n), "type": "VEC3"})
        accessors.append({"bufferView": tv, "componentType": 5126, "count": len(uvs), "type": "VEC2"})
        page = T[tex][0]
        materials.append({
            "name": tex,
            "pbrMetallicRoughness": {"baseColorFactor": [1, 1, 1, 1], "metallicFactor": 0, "roughnessFactor": 1},
            "doubleSided": True,
            "extras": {"description": "Drawn with a picture of the game: BG/%s.TIM in the CLUT row named here, "
                                      "read from the player's import when the model is drawn. No picture is in "
                                      "this file." % page,
                       "textured": True, "tim": "BG/%s.TIM" % page,
                       "png": pictures.get(("BG/%s.TIM" % page, palettes[tex]), "textures/BG/%s.png" % page),
                       "palette": palettes[tex], "tim_width": 256,
                       "tim_height": 256, "tim_page_u": 0, "tim_page_v": 0, "semi_transparent": False},
        })
        a = len(accessors)
        primitives.append({"attributes": {"POSITION": a - 3, "NORMAL": a - 2, "TEXCOORD_0": a - 1},
                           "material": len(materials) - 1})
    name = os.path.splitext(os.path.basename(path))[0]
    doc = {
        "asset": {"version": "2.0", "generator": "cybil_story convert/passage/gen_passage.py"},
        "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": name}],
        "meshes": [{"name": name, "primitives": primitives}], "materials": materials,
        "buffers": [{"byteLength": offset}], "bufferViews": views, "accessors": accessors,
    }
    js = json.dumps(doc, separators=(",", ":")).encode()
    while len(js) % 4:
        js += b" "
    binary = b"".join(bin_parts)
    with open(path, "wb") as f:
        f.write(struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(binary)))
        f.write(struct.pack("<II", len(js), 0x4E4F534A) + js)
        f.write(struct.pack("<II", len(binary), 0x004E4942) + binary)



# ---- the rooms -----------------------------------------------------------------------------------------------------

# Room 37 of map2_s00 (the house on Levin Street): its hall (cell THR0305) and its kitchen (THR0205). The three locks
# of the kitchen door (CHTGI0*), the town map on the wall (MAP00_NE) and the kitchen door itself (DOOR00_F, louvred,
# which reads as a shutter; the passage draws a panelled one) are left out.
ROOM37 = [
    ("THR0305", "THR02HM2", 0), ("THR0305", "ROUKA_BA", 0), ("THR0205", "THR02HM1", 0), ("THR0205", "JYGCH", 0),
    ("THR0205", "NABE2", 0),
]
ROOM37_FLOORS = [(112.0, 216.0, 120.0, 222.65), (120.0, 216.0, 127.55, 219.52)]
ROOM37_ZONES = (78, 79, 80, 81, 82)  # its camera zones in the map's camera list
# Sides the kitchen's model leaves open that the room's own collision closes: the hall end of the low cupboard, the
# back door (drawn, not a model).
ROOM37_WALLS = [((118.0, 216.0), (118.0, 216.55)), ((112.0, 215.98), (112.0, 217.02))]

# The gate house: the table laid for two, the hall bare but for its pictures.
HOUSE_1 = ROOM37 + [
    ("THR0305", "GAKU04_N", 0), ("THR0305", "GAKU05_N", 0), ("THR0205", "NABE", 0), ("THR0205", "NABE", 1),
    ("THR0205", "TUBO_NEA", 0), ("THR0205", "CHAIR00", 0), ("THR0205", "CHAIR00", 3),
    ("THR0205", "CHAIR00", 1), ("THR0205", "CHAIR00", 2),
    ("THR0205", "PLATE_NE", 0), ("THR0205", "PLATE_NE", 1), ("THR0205", "CUP", 2), ("THR0205", "CUP", 3),
    ("THR0205", "GAKU00_N", 0), ("THR0205", "GAKU01_N", 0), ("THR0205", "GAKU00_N", 2),
]
# The blue-door house: its plants, dishes left on the side, the chairs round the table, other pictures.
HOUSE_3 = ROOM37 + [
    ("THR0305", "GSS0", 1), ("THR0305", "GAKU05_N", 0), ("THR0205", "PLATES_N", 0), ("THR0205", "PLATES_N", 1),
    ("THR0205", "PLATES_N", 2), ("THR0205", "CUP", 0), ("THR0205", "CUP", 1), ("THR0205", "CYL7", 0),
    ("THR0205", "CHAIR00", 1), ("THR0205", "CHAIR00", 2), ("THR0205", "CHAIR00", (113.9, -0.5, 217.3, 90.0)),
    ("THR0205", "POT", 0), ("THR0205", "GAKU02_N", 0), ("THR0205", "GAKU03_N", 0), ("THR0205", "GAKU02_N", 1),
]

# Where each room goes: (dx, dz) added to the game's place.
D_HOUSE_1 = (-20.0, -495.0)
D_HOUSE_3 = (-150.0, -495.0)
D_YARD = (-30.0, -650.0)  # the yard's plan below is drawn 30 m east and 650 m north of where it is built

# The yard is a court between two rows of the town's street faces, each piece where its street places it moved by
# (dx, dz), the street's ground `sink` below the yard's (its pavement and the foot of its steps under the grass).
# On the east the faces the three houses show Ellroy Street (cells THR02FF, THR02FE), turned round to face the yard
# (mirrored across x = YARD_STREET_X / 2) in the order they stand in: from the north the gate house, the white house on
# the cliff (lifted out of the slope it sinks into on the street), the blue-door house, the neighbour's to the south.
# On the west, facing them, the brown terrace of flats further up the street, a fence past its end. East: (cell, model,
# lift); west: (cell, model, (dx, dz)).
YARD_HOUSES = [("THR02FF", "THR3101", 0.0), ("THR02FE", "THR3201", 1.3), ("THR02FE", "THR3202", 0.0),
               ("THR02FE", "THR3203", 0.0)]
YARD_STREET_X, YARD_STREET_DZ, YARD_SINK = 162.15, 427.0, 0.5
YARD_WEST = [("THR02FF", "THR3102", (-50.0, 403.0)), ("THR02FF", "THR3103", (-50.0, 403.0)),
             ("THR02FF", "THR3104", (-50.0, 403.0))]
YARD_WEST_SINK = 0.2


class Room:
    def __init__(self, name, zones, mirror_z=None):
        self.name, self.zones, self.mirror_z = name, zones, mirror_z
        self.objects, self.walls, self.floors, self.cameras, self.glows = [], [], [], [], []
        self.mesh = Mesh()
        self.origin = None

    def z(self, z):
        """A place of the room's plan (after the offset) where it stands: mirrored rooms turn round."""
        return z if self.mirror_z is None else 2 * self.mirror_z - z

    def piece(self, area, names, cell, model, which, shift, mirror_x=False, step=0.3):
        """One of the game's models where the cell places it (`which`: the cell's placement) or at an own pose (x, y,
        z, yaw), moved by `shift`. `mirror_x`: drawn mirrored across its own x axis (the pose already the mirrored
        one), in a room that is not mirrored itself."""
        x, y, z, yaw = area.pose(cell, model, which) if isinstance(which, int) else which
        mirror = self.mirror_z is not None or mirror_x
        if self.mirror_z is not None:
            yaw = 180.0 - yaw
        yaw = round((yaw + 180.0) % 360.0 - 180.0, 3)
        at = (round(x + shift[0], 3), round(y, 3), round(self.z(z + shift[1]), 3))
        key = (cell, model, mirror)
        if key not in names:
            names[key] = "CYP%03d" % (len(names) + 1)
        source = {"map": "map2_s00", "model": model}
        if (cell, model) in area.lib:
            source["cell"] = cell
        if mirror:
            source["mirror"] = True
        self.objects.append({"name": "CybilPassage_%s_%d" % (self.name, len(self.objects) + 1),
                             "model": names[key], "map_model": source, "position": list(at),
                             "rotation": [0, yaw, 0]})
        self.walls += sides(area.triangles(cell, model), yaw, at, mirror, step)
        return at

    def floor(self, x0, z0, x1, z1, ground):
        za, zb = sorted((self.z(z0), self.z(z1)))
        self.floors.append((x0, za, x1, zb, ground))

    def zone(self, part, rec, shift):
        """One of the map's camera zones, moved with the room (and mirrored with it)."""
        dx, dz = shift
        out = {"id": "cybil_story:passage_%s_%s" % (self.name, part), "kind": "zone", "story": STORY}
        for key, plan in (("switch_area", rec["switch"]), ("road_area", rec["road"])):
            za, zb = sorted((self.z(plan[2] + dz), self.z(plan[3] + dz)))
            out[key] = [round(plan[0] + dx, 4), round(plan[1] + dx, 4), round(za, 4), round(zb, 4)]
        for key in ("flags", "area_size", "road_type", "move_y", "camera_move", "road_max_y", "road_min_y",
                    "watch_offset_y", "lens_flare", "fix_angle_x", "fix_angle_y"):
            out[key] = rec[key]
        # Room 37 sets some cameras on the line of a wall or over its ceiling (3 m), out of the 4:3 picture's sight of
        # what lies past them; a wide picture shows it. Each camera is kept 0.35 m inside the room, under the ceiling.
        if rec["road_max_y"] < -2.8:
            out["road_max_y"] = out["road_min_y"] = -2.8
        x0, x1, za, zb = out["road_area"]
        inside = [f for f in self.floors if f[0] - 0.01 <= x0 <= f[2] + 0.01 and f[1] - 0.01 <= za <= f[3] + 0.01]
        if inside and x0 == x1 and za == zb:
            f = inside[0]
            x = min(max(x0, f[0] + 0.35), f[2] - 0.35)
            z = min(max(za, f[1] + 0.35), f[3] - 0.35)
            out["road_area"] = [round(x, 4), round(x, 4), round(z, 4), round(z, 4)]
        if self.mirror_z is not None and rec["fix_angle_y"]:
            out["fix_angle_y"] = (128 - rec["fix_angle_y"] + 128) % 256 - 128  # a byte of a turn
        self.cameras.append(out)


def room37(room, area, names, models, shift, zones):
    for cell, model, which in models:
        room.piece(area, names, cell, model, which, shift)
    for a, b in ROOM37_WALLS:
        room.walls.append(tuple((p[0] + shift[0], round(room.z(p[1] + shift[1]), 3)) for p in (a, b)))
    for x0, z0, x1, z1 in ROOM37_FLOORS:
        room.floor(x0 + shift[0], z0 + shift[1], x1 + shift[0], z1 + shift[1], 8)
    for i, rec in enumerate(zones):
        room.zone("%d" % (i + 1), rec, shift)
    # Room 37's floor leaves out what stands on it (the counters, the sideboards, the cabinets' corners): seen from
    # above, as the third-person camera may, those would be holes. Its boards again, a little under its own floor.
    for x0, z0, x1, z1 in ROOM37_FLOORS:
        za, zb = sorted((room.z(z0 + shift[1]), room.z(z1 + shift[1])))
        room.mesh.flat("boards", x0 + shift[0], za, x1 + shift[0], zb, -0.004, tile=1.0)
    # The back door: the hall's panelled door in the kitchen door's frame, both faces, its transom boarded up.
    x = 112.0 + shift[0]
    zs = [room.z(z + shift[1]) for z in (216.13, 216.505, 216.88)]
    for (za, zb), mid in (((zs[0], zs[1]), "door_mid"), ((zs[1], zs[2]), "door_knob")):
        for tex, y0, y1 in (("door_low", 0.0, 1.0), (mid, 1.0, 1.5), ("door_top", 1.5, 2.0), ("fence", 2.0, 2.9)):
            room.mesh.wall(tex, x, za, x, zb, y0, y1, tile=1.0)
            room.mesh.wall(tex, x, zb, x, za, y0, y1, tile=1.0)
    # Behind the outer doors' transom panes room 37 has nothing (its street is far off): a wall of dark boards there.
    for x, z0, z1 in ((127.75, 216.0, 219.52), (111.8, 216.0, 222.65)):
        za, zb = room.z(z0 + shift[1]), room.z(z1 + shift[1])
        room.mesh.wall("fence", x + shift[0], za, x + shift[0], zb, 0.0, 3.2, tile=2.0)
        room.mesh.wall("fence", x + shift[0], zb, x + shift[0], za, 0.0, 3.2, tile=2.0)
    room.origin = (116 + shift[0], room.z(219 + shift[1]))


# The yard's own furniture, in the plan's frame: (cell, model, x, y, z, yaw). Two tables laid out on the patio, the
# chairs round them, benches, a can, a stool and rubbish bags as the game's yards have them.
YARD_PROPS = [
    ("THR0109", "TABLE", 52.7, -0.38, 375.6, 0.0), ("THR0109", "TABLE1", 52.7, -0.38, 375.6, 0.0),
    ("THR0109", "ISU", 52.7, 0.0, 376.6, 0.0), ("THR0109", "ISU", 52.7, 0.0, 374.6, 180.0),
    ("THR0109", "ISU", 51.7, 0.0, 375.6, 270.0), ("THR0109", "ISU", 53.7, 0.0, 375.5, 100.0),
    ("THR0309", "TABLE", 52.9, -0.38, 379.6, 0.0), ("THR0309", "TABLE1_B", 52.9, -0.38, 379.6, 0.0),
    ("THR0309", "ISU", 52.8, 0.0, 380.6, 10.0), ("THR0309", "ISU", 51.9, 0.0, 379.7, 260.0),
    ("THR0309", "ISU", 54.0, 0.0, 379.3, 140.0), ("THR0309", "ISU", 51.3, 0.0, 377.6, 215.0),
    ("THRFEFB", "BENCHI1", 50.9, 0.0, 386.0, 90.0), ("THRFEFB", "BENCHI2_", 50.9, 0.0, 369.0, 90.0),
    ("THRFEFC", "TRASH1", 51.0, 0.0, 364.0, 0.0), ("THR0006", "STOOL1", 55.0, 0.0, 375.0, -101.0),
    (None, "THR0041", 63.4, 0.0, 386.4, 0.0), (None, "THR0041", 50.8, 0.0, 393.6, 30.0),
]
# Trees (TREE02, the town's own, with its crown of leaves) in the yard and round it, past the fences and the houses,
# so that nothing beyond is seen: x, z, yaw; and bushes: x, z.
YARD_TREES = [
    (55.0, 393.8, -57.0), (53.0, 364.2, 40.0),
    (40.5, 397.5, 30.0), (47.0, 398.2, -60.0), (54.0, 397.4, 120.0), (61.0, 398.0, 0.0), (68.0, 397.6, 80.0),
    (39.5, 359.6, 0.0), (46.0, 359.0, 150.0), (47.0, 365.5, 70.0), (46.5, 369.5, 200.0), (53.0, 359.8, -30.0),
    (60.0, 359.2, 60.0), (67.0, 359.6, -120.0),
    (73.5, 361.0, 10.0), (37.0, 367.0, 90.0), (36.5, 375.0, -40.0), (37.5, 383.0, 170.0), (36.0, 391.0, 20.0),
    (74.0, 369.0, 45.0), (73.5, 378.0, -150.0), (74.5, 387.0, 100.0), (73.0, 395.0, 0.0),
]
YARD_BUSHES = [(63.3, 371.6), (50.7, 388.8), (50.7, 371.4), (63.3, 384.6), (58.6, 394.4)]
# The doors of the yard, in the plan's frame, on the front of each house's steps: the gate house's, the white
# house's (it does not open), the blue-door house's and the neighbour's (locked).
YARD_DOORS = {"yard_house_1": (62.4, 392.0), "yard_white": (63.2, 381.9), "yard_house_3": (62.4, 374.0),
              "yard_neighbour": (62.45, 368.0)}
YARD_OUT = {"house_1": (61.9, 392.0), "house_3": (61.9, 374.0)}


def build_yard(yd, area, names, doors):
    dx, dz = D_YARD

    def at(x, z):
        return (x + dx, z + dz)

    for cell, model, (mx, mz) in YARD_WEST:
        x, y, z, yaw = area.pose(cell, model, 0)
        yd.piece(area, names, cell, model, (x + mx, y + YARD_WEST_SINK, z + mz, yaw), (dx, dz), step=-100.0)
    for cell, model, lift in YARD_HOUSES:
        x, y, z, yaw = area.pose(cell, model, 0)
        pose = (YARD_STREET_X - x, y + YARD_SINK - lift, z + YARD_STREET_DZ, -yaw)
        yd.piece(area, names, cell, model, pose, (dx, dz), mirror_x=True, step=-100.0)
    for cell, model, x, y, z, yaw in YARD_PROPS:
        yd.piece(area, names, cell or "THR0109", model, (x, y, z, yaw), (dx, dz))
    for x, z, yaw in YARD_TREES:
        yd.piece(area, names, "THR0109", "TREE02", (x, 0.0, z, yaw), (dx, dz))
        yd.glows.append((x + dx, -1.5, z + dz, 0))
        if not (49.0 < x < 65.0 and 362.6 < z < 395.0):
            continue  # past the fences: out of her reach
        px, pz = at(x, z)
        yd.walls += [((px - 0.15, pz - 0.15), (px + 0.15, pz - 0.15)), ((px + 0.15, pz - 0.15), (px + 0.15, pz + 0.15)),
                     ((px + 0.15, pz + 0.15), (px - 0.15, pz + 0.15)), ((px - 0.15, pz + 0.15), (px - 0.15, pz - 0.15))]
    for x, z in YARD_BUSHES:
        yd.glows.append((x + dx, -0.1, z + dz, 1))
        px, pz = at(x, z)
        yd.walls += [((px - 0.4, pz - 0.4), (px + 0.4, pz - 0.4)), ((px + 0.4, pz - 0.4), (px + 0.4, pz + 0.4)),
                     ((px + 0.4, pz + 0.4), (px - 0.4, pz + 0.4)), ((px - 0.4, pz + 0.4), (px - 0.4, pz - 0.4))]

    m = yd.mesh
    # the ground round the yard, so that nothing beyond its fences and roofs stands over nothing
    m.flat("grass", 40.0 + dx, 352.0 + dz, 76.0 + dx, 405.0 + dz, -0.02, tile=1.0)

    def fence(x0, z0, x1, z1):
        a, b = at(x0, z0), at(x1, z1)
        m.fence(a[0], a[1], b[0], b[1], h=2.0)
        yd.walls.append((a, b))

    def low_wall(x0, z0, x1, z1, h=0.5, t=0.22):
        """A low brick wall, `t` thick, on the line from (x0, z0) to (x1, z1)."""
        a, b = at(x0, z0), at(x1, z1)
        ln = math.dist(a, b)
        nx, nz = -(b[1] - a[1]) / ln * t / 2, (b[0] - a[0]) / ln * t / 2
        m.wall("brick", a[0] + nx, a[1] + nz, b[0] + nx, b[1] + nz, 0.0, h, tile=1.0)
        m.wall("brick", b[0] - nx, b[1] - nz, a[0] - nx, a[1] - nz, 0.0, h, tile=1.0)
        m.wall("brick", a[0] - nx, a[1] - nz, a[0] + nx, a[1] + nz, 0.0, h, tile=1.0)
        m.wall("brick", b[0] + nx, b[1] + nz, b[0] - nx, b[1] - nz, 0.0, h, tile=1.0)
        m.quad("brick", (a[0] + nx, -h, a[1] + nz), (b[0] + nx, -h, b[1] + nz), (b[0] - nx, -h, b[1] - nz),
               (a[0] - nx, -h, a[1] - nz))
        yd.walls.append((a, b))

    def flat(tex, x0, z0, x1, z1, lift, tile):
        a, b = at(x0, z0), at(x1, z1)
        m.flat(tex, a[0], a[1], b[0], b[1], lift, tile=tile)

    def wall_line(*pts):
        for p, q in zip(pts, pts[1:]):
            yd.walls.append((at(*p), at(*q)))

    # The ends of the court: plank fences from row to row, trees past them.
    fence(49.0, 395.0, 64.0, 395.0)
    fence(49.0, 362.6, 64.4, 362.6)
    # The houses' fronts as walls, with their steps and the gate house's bay window; the white house's porch posts.
    wall_line((64.0, 395.0), (64.0, 393.1), (62.35, 393.1), (62.35, 390.9), (62.7, 390.9), (62.7, 389.0),
              (64.0, 389.0), (64.0, 387.0), (63.15, 387.0), (63.15, 379.0), (64.0, 379.0), (64.0, 375.1),
              (62.35, 375.1), (62.35, 372.9), (64.0, 372.9), (64.0, 369.1), (62.4, 369.1), (62.4, 366.9),
              (64.15, 366.9), (64.15, 362.6))
    # The flats' front on the west, a fence on from their end.
    wall_line((49.0, 395.0), (50.1, 395.0), (50.1, 371.0))
    fence(50.1, 371.0, 50.1, 362.6)
    # The gate house's terrace before its steps: tiles in low brick walls, open to the path.
    flat("tiles", 59.4, 388.4, 62.7, 394.8, 0.012, 0.5)
    low_wall(59.4, 388.4, 62.7, 388.4, h=0.6)
    low_wall(59.4, 388.4, 59.4, 390.6, h=0.6)
    low_wall(59.4, 392.6, 59.4, 394.8, h=0.6)
    # The common patio before the flats: its tiles, a low wall on the path's side with a gap.
    flat("tiles", 50.2, 373.0, 55.6, 382.2, 0.012, 0.5)
    low_wall(55.6, 373.0, 55.6, 376.6, h=0.6)
    low_wall(55.6, 378.6, 55.6, 382.2, h=0.6)
    # The path of paving slabs down the court, with a branch to each house's steps.
    flat("paving", 56.8, 365.4, 58.0, 392.6, 0.008, 1.2)
    flat("paving", 58.0, 391.4, 59.4, 392.6, 0.008, 1.2)
    flat("paving", 58.0, 381.3, 63.15, 382.5, 0.008, 1.2)
    flat("paving", 58.0, 373.4, 62.35, 374.6, 0.008, 1.2)
    flat("paving", 58.0, 367.4, 62.4, 368.6, 0.008, 1.2)
    flat("paving", 55.6, 377.0, 56.8, 378.2, 0.008, 1.2)

    a, b = at(49.0, 362.6), at(65.0, 395.0)
    yd.floor(a[0], a[1], b[0], b[1], 3)
    # The camera as the game's yards have it: behind her, a little above, kept inside the yard (off the fences and the
    # houses' walls).
    s0, s1 = at(49.0, 362.6), at(65.0, 395.0)
    r0, r1 = at(52.2, 364.6), at(61.2, 392.8)
    yd.cameras.append({"id": "cybil_story:passage_yard", "kind": "zone", "story": STORY,
                       "switch_area": [s0[0], s1[0], s0[1], s1[1]], "road_area": [r0[0], r1[0], r0[1], r1[1]],
                       "flags": 16, "area_size": 2, "road_type": 0, "move_y": 3, "camera_move": 0,
                       "road_max_y": -2.6, "road_min_y": -2.6, "watch_offset_y": -0.6875, "lens_flare": 0,
                       "fix_angle_x": 0, "fix_angle_y": 0})
    for k, (x, z) in YARD_DOORS.items():
        doors[k] = (x + dx, z + dz, 192)
    for k, (x, z) in YARD_OUT.items():
        doors["yard_from_" + k] = (x + dx, z + dz, 3072)
    yd.origin = at(56.0, 378.0)


def build(gamedata):
    area = Area(os.path.join(gamedata, "maps", "areas", "THR.glb"))
    cams = {c["index"]: c for c in json.load(open(os.path.join(gamedata, "maps", "map2_s00", "map.json")))["cameras"]}
    zones37 = [cams[i] for i in ROOM37_ZONES]
    names = {}
    doors = {}

    # The gate house: room 37 mirrored across its middle (z), the gate at the hall's end, the back door the kitchen's.
    dx, dz = D_HOUSE_1
    h1 = Room("house_1", [{"x": 2, "z": -7}], mirror_z=(216.0 + 222.65) / 2 + dz)
    room37(h1, area, names, HOUSE_1, D_HOUSE_1, zones37)
    doors["house_1_front"] = (127.5 + dx, h1.z(217.0 + dz), 192)
    doors["gate_in"] = (126.8 + dx, h1.z(217.0 + dz), 3072)
    doors["house_1_back"] = (112.0 + dx, h1.z(216.5 + dz), 64)
    doors["house_1_from_yard"] = (112.6 + dx, h1.z(216.5 + dz), 1024)

    # The blue-door house: room 37 as it is.
    dx, dz = D_HOUSE_3
    h3 = Room("house_3", [{"x": -1, "z": -7}])
    room37(h3, area, names, HOUSE_3, D_HOUSE_3, zones37)
    doors["house_3_front"] = (127.5 + dx, 217.0 + dz, 192)
    doors["house_3_from_street"] = (126.8 + dx, 217.0 + dz, 3072)
    doors["house_3_back"] = (112.0 + dx, 216.5 + dz, 64)
    doors["house_3_from_yard"] = (112.6 + dx, 216.5 + dz, 1024)

    # The yard.
    yd = Room("yard", [{"x": 0, "z": -7}, {"x": 0, "z": -8}])
    build_yard(yd, area, names, doors)
    return area, names, [h1, yd, h3], doors


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    gamedata = sys.argv[1]
    palettes = {tex: (row if row is not None else palette_of(gamedata, page, rect))
                for tex, (page, rect, row) in T.items()}
    pictures = picture_files(gamedata)
    area, names, rooms, doors = build(gamedata)
    if os.environ.get("PASSAGE_DUMP"):  # the added geometry for a preview outside the game
        json.dump({r.name: {t: [p[0][i:i + 3] for i in range(0, len(p[0]), 3)] for t, p in r.mesh.parts.items()}
                   for r in rooms}, open(os.environ["PASSAGE_DUMP"], "w"))

    objects, solids, cameras = [], [], []
    for name in os.listdir(OUT_MODELS):
        if name.startswith("passage_") and name.endswith(".glb"):
            os.remove(os.path.join(OUT_MODELS, name))
    for room in rooms:
        if room.mesh.triangles():
            glb = "passage_%s.glb" % room.name
            write_glb(os.path.join(OUT_MODELS, glb), room.mesh, room.origin, palettes, pictures)
            model = "CYP_" + room.name.replace("house_", "H").upper()  # one model id a room: the engine loads it once
            room.objects.append({"name": "CybilPassage_%s_added" % room.name, "model": model,
                                 "item_model": {"file": "cybil_story/" + glb, "scale": 1.0},
                                 "position": [room.origin[0], 0.0, room.origin[1]], "rotation": [0, 0, 0]})
        for o in room.objects:
            o["zones"] = room.zones
            o["flags_set"] = [AS_CYBIL]
        objects += room.objects
        walls = merged(room.walls)
        for i, (a, b) in enumerate(walls):
            solids.append({"id": "cybil_story:passage_%s_wall_%d" % (room.name, i + 1), "wall": [list(a), list(b)],
                           "top": -6.0})  # over a room's ceiling: the camera's rays rise above 2.5 m
        for i, (x0, z0, x1, z1, ground) in enumerate(room.floors):
            floor = {"id": "cybil_story:passage_%s_floor_%d" % (room.name, i + 1),
                     "floor": [round(x0, 3), round(z0, 3), round(x1, 3), round(z1, 3)], "y": 0.0, "ground": ground}
            if room.name != "yard":
                floor["ceiling"] = -2.95  # room 37's ceiling is 3 m up
            solids.append(floor)
        for i, (x, y, z, kind) in enumerate(room.glows):
            solids.append({"id": "cybil_story:passage_%s_leaves_%d" % (room.name, i + 1),
                           "glow": [round(x, 3), y, round(z, 3)], "kind": kind})
        cameras += room.cameras
        print("%s: %d objects, %d walls, %d added triangles" % (room.name, len(room.objects), len(walls),
                                                                  room.mesh.triangles()))

    path = os.path.join(MAP_DIR, "world_objects.json")
    doc = json.load(open(path))
    doc["objects"] = [o for o in doc["objects"] if not o["name"].startswith("CybilPassage")] + objects
    with open(path, "w") as f:
        json.dump(doc, f, indent=2)
        f.write("\n")
    with open(os.path.join(MAP_DIR, "mod_collision.json"), "w") as f:
        json.dump({"description": "Cybil's story: the floors and walls of the service-gate passage, three rooms in an "
                                  "empty part of the map south of the town (z below -250 m), written by "
                                  "convert/passage/gen_passage.py with the rooms' objects: the walls are the sides "
                                  "of the game's own pieces where they stand there, and of what the mod adds. "
                                  "Nothing of the game's story stands there.", "solids": solids}, f, indent=1)
        f.write("\n")
    with open(os.path.join(MAP_DIR, "mod_cameras.json"), "w") as f:
        json.dump({"description": "Cybil's story: the camera zones of the service-gate passage (scripts/main.lua "
                                  "PASSAGE), written by convert/passage/gen_passage.py: in the two houses the "
                                  "game's own zones of room 37, the house they are made of (mirrored with the gate "
                                  "house), and a zone of the yard as the game's yards have.",
                   "cameras": cameras}, f, indent=1)
        f.write("\n")
    for k, (x, z, h) in doors.items():
        print("door %-28s %8.3f %8.3f %5d" % (k, x, z, h))


if __name__ == "__main__":
    main()
