#!/usr/bin/env python3
"""S31 Cyberdeck — keyboard base + bottom lid (solidcraft CLI).  rev 2026-12-12 (e — neck-clamp hinge).

Geometry (user spec): keys RECESSED into the base; only the keycap protrudes
PROTRUDE mm above a flush border + palm-rest plane; no interior ribs; low profile.

    solidcraft-cli run case/out/base.json --out case/out/keyboard_base.stl
    solidcraft-cli run case/out/lid.json  --out case/out/keyboard_lid.stl

Origin: X centered on the key field, Y=0 at field center, Z=0 at grid-plate top
face (down = negative). See docs/case-keyboard-base.md.
"""
import os

# ---------------- parameters ----------------
PITCH        = 19.05
NC, NR       = 14, 5
FIELD_W      = NC * PITCH                 # 266.7
FIELD_D      = NR * PITCH                 # 95.25
HF_W, HF_D   = FIELD_W / 2, FIELD_D / 2   # 133.35, 47.625

CUTOUT       = 14.1                       # 14.0 nominal + 0.1 printer allowance
RELIEF       = 15.0                       # clip relief pocket under the plate
PLATE_T      = 3.0                        # 1.5 clip ledge + 1.5 relief zone
WALL         = 2.5
CAP_CLEAR    = 0.5                        # well inner face outside field boundary

CAP_TOP      = 12.0                       # keycap top above plate top (Cherry profile:
PROTRUDE     = 1.0                        #   cap body ~9.4 + rim ~2-3 above plate)
P            = CAP_TOP - PROTRUDE         # 11.0 = border / palm-rest top plane

PIN_DEPTH    = 8.3                        # switch pin bottom below plate top
WIRE_CLEAR   = 4.0                        # solder/wire room below the pins
FLOOR        = -(PIN_DEPTH + WIRE_CLEAR)  # -12.3 interior floor = lid mating plane

CELL_D       = 18.5                       # 18650 envelope diameter
CELL_L       = 65.2                       # 18650 envelope length (unprotected)
BAY_GAP      = 1.0                        # end gap per end
BAY_LEN      = 3 * CELL_L + 2 * BAY_GAP   # 197.6
BAY_W        = CELL_D + 0.5               # 19.0
BAY_CEIL     = FLOOR + CELL_D + 0.5       # 6.7  bay ceiling = palm-rest slab underside

# footprint (well edge -> border frame -> wall)
WELL_X   = HF_W + CAP_CLEAR               # 133.85 well inner face (X)
WELL_YF  = -(HF_D + CAP_CLEAR)            # -48.125 well inner face (front Y)
WELL_YR  =  HF_D + CAP_CLEAR              # +48.125 well inner face (rear Y)
X_IN_HALF  = WELL_X + 2.5                 # 136.35 side-wall inner face
X_OUT_HALF = X_IN_HALF + WALL             # 138.85
Y_FRONT_IN  = -73.625                     # front-wall inner face
Y_FRONT_OUT = Y_FRONT_IN - WALL           # -76.125
Y_REAR_IN   = 50.625                      # rear-wall inner face
Y_REAR_OUT  = Y_REAR_IN + WALL            # +53.125

# battery bay (front strip, axis along X) + Pico pocket beside it
BAY_X0, BAY_X1   = -127.6, 70.0           # 197.6 long
BAY_Y0, BAY_Y1   = -73.125, -54.125       # 19.0 wide
PICO_X0, PICO_X1 = 74.0, X_IN_HALF        # Pico pocket (board sits toward the right wall)
PICO_Y0, PICO_Y1 = -73.625, -51.625       # 22.0 wide (board 21 + 0.5/side clearance)
PICO_XC = X_IN_HALF - 25.5                # 110.85 board centre X (USB edge at the wall)
PICO_YC = -62.625                         # board centre Y (= USB notch centre)
# Pico mounting bosses: M2 self-tap, at the board hole grid (47.0 x 11.4 pattern)
PICO_BOSS_R, PICO_BOSS_H = 2.5, 4.0       # Ø5 x 4 tall -> tops at FLOOR+4 = -8.3
PICO_BOSS_PILOT_R = 0.8                   # Ø1.6 pilot, through the boss
PICO_HOLE_DX, PICO_HOLE_DY = 23.5, 5.7    # hole-grid offsets from board centre
PICO_BOSS_POS = [(PICO_XC - PICO_HOLE_DX, PICO_YC - PICO_HOLE_DY),
                 (PICO_XC - PICO_HOLE_DX, PICO_YC + PICO_HOLE_DY),
                 (PICO_XC + PICO_HOLE_DX, PICO_YC - PICO_HOLE_DY),
                 (PICO_XC + PICO_HOLE_DX, PICO_YC + PICO_HOLE_DY)]
# wire pass-through in the front border wall (well interior -> Pico pocket), >= 3 cm
WIRE_CHAN_W = 40.0                        # 40 mm wide (user: at least 3 cm)
WIRE_CHAN_X0 = PICO_XC - WIRE_CHAN_W / 2  # 90.85
WIRE_CHAN_X1 = PICO_XC + WIRE_CHAN_W / 2  # 130.85

# lid-screw bosses: M3 heat-set inserts, pilot Ø4.1 x 7, fused into corner walls
BOSS_R, BOSS_H, BOSS_PILOT_R, BOSS_PILOT_D = 4.0, 10.0, 2.05, 7.0
BOSS_FUSE = 2.0                           # overlap into the two adjacent walls
BOSS_X  = X_IN_HALF - (BOSS_R - BOSS_FUSE)   # 134.35
BOSS_YF = Y_FRONT_IN + (BOSS_R - BOSS_FUSE)  # -71.625
BOSS_YR = 49.0                            # rear: clears rear-row housings (>4 mm away)
BOSS_POS = [(-BOSS_X, BOSS_YF), (BOSS_X, BOSS_YF), (-BOSS_X, BOSS_YR), (BOSS_X, BOSS_YR)]

# ports
USB_NOTCH_YC, USB_NOTCH_W = -62.625, 12.0     # right wall: Pico micro-USB access
USB_NOTCH_Z0, USB_NOTCH_Z1 = FLOOR, FLOOR + 9.3   # up to -3.0: raised Pico's USB sits in it
CABLE_PORT_XC, CABLE_PORT_W = 0.0, 14.0       # deck UART/power cable
CABLE_PORT_Z0, CABLE_PORT_Z1 = FLOOR, FLOOR + 8.0

# neck-clamp hinge: case grows REARWARD (not wider). The rear is narrowed into a
# tongue — both side walls set back (inward) across the FULL height. The lid arms
# drop straight down alongside and clamp the neck from both sides; a blind M5 pivot
# hole in the neck's side opens OUTWARD — visible from the side.
HINGE_EXT      = 24.0                         # rear neck depth
Y_REAR_EXT_OUT = Y_REAR_OUT + HINGE_EXT      # 77.125 new rear face
HINGE_Y        = 65.0                         # pivot-axis Y (mid neck)
HINGE_Z        = (FLOOR + P) / 2               # pivot at MID-HEIGHT of the base (user spec), not the top
ARM_T          = 5.0                          # lid-arm thickness (user spec)
NECK_INSET     = ARM_T                        # side walls set back this much -> neck/tongue
HINGE_HOLE_R   = 3.25                         # M5 heat-set insert pilot Ø6.5
HINGE_HOLE_D   = 10.0                         # pilot depth (blind)
NECK_CHAMFER   = 10.0                         # neck rear-top relief -> wide tilt-back

LID_T = 5.0
BLANKS = {(2, 13), (4, 3), (4, 4), (4, 5), (4, 8), (4, 9), (4, 10)}  # (r,c) 0-based; r4 c2 = LAlt since 2026-12-17

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out")

# ---------------- helpers ----------------
def step(cmd, **params):
    return {"command": cmd, "params": params}

def box(name=None, corner=(0, 0, 0), size=(0, 0, 0), op="new", targets=None):
    p = {"length": size[0], "width": size[1], "height": size[2],
         "corner": list(corner), "operation": op}
    if name: p["body_name"] = name
    if targets: p["targets"] = targets
    return step("solid.box", **p)

def cyl(name=None, radius=0, height=0, base=(0, 0, 0), axis="Z", op="new", targets=None):
    p = {"radius": radius, "height": height, "base": list(base),
         "axis": axis, "operation": op}
    if name: p["body_name"] = name
    if targets: p["targets"] = targets
    return step("solid.cylinder", **p)

def combine_cut(target, tool_steps):
    return step("solid.combine", target=target,
                tools=[t["params"]["body_name"] for t in tool_steps],
                operation="cut")

def key_centers():
    for r in range(NR):
        # Row order (user 2026-12-12: was upside down): r=NR-1 = row 5 (split
        # spacebar) is the FRONT row at the palm rest; r=0 = row 1 (number row,
        # continuous) is the REAR row.
        y = ((NR - 1 - r) - (NR - 1) / 2) * PITCH
        for c in range(NC):
            x = (c - (NC - 1) / 2) * PITCH
            yield r, c, x, y

# ---------------- base ----------------
def base_steps():
    B = ["base"]
    s = []
    # solid block: floor .. P, full footprint (extended rearward for the hinge)
    s.append(box("base", (-X_OUT_HALF, Y_FRONT_OUT, FLOOR),
                 (2 * X_OUT_HALF, Y_REAR_EXT_OUT - Y_FRONT_OUT, P - FLOOR)))
    # key well: recess from P down to plate top (Z=0)
    s.append(box(corner=(-WELL_X, WELL_YF, 0.0),
                 size=(2 * WELL_X, WELL_YR - WELL_YF, P), op="cut", targets=B))
    # interior below the plate: open down to the floor (plate -3..0 stays as well floor)
    s.append(box(corner=(-WELL_X, WELL_YF, FLOOR),
                 size=(2 * WELL_X, WELL_YR - WELL_YF, -PLATE_T - FLOOR),
                 op="cut", targets=B))
    # battery bay pocket (under the palm-rest slab, opens downward)
    s.append(box(corner=(BAY_X0, BAY_Y0, FLOOR),
                 size=(BAY_LEN, BAY_W, BAY_CEIL - FLOOR), op="cut", targets=B))
    # Pico pocket (beside the bay, opens downward; Pico sits on the mounting bosses)
    s.append(box(corner=(PICO_X0, PICO_Y0, FLOOR),
                 size=(PICO_X1 - PICO_X0, PICO_Y1 - PICO_Y0, BAY_CEIL - FLOOR),
                 op="cut", targets=B))
    # wire pass-through: a >=3 cm doorway through the front border wall, joining the
    # well interior (floor .. plate underside) to the Pico pocket for the matrix fan-out
    s.append(box(corner=(WIRE_CHAN_X0, PICO_Y1 - 1.0, FLOOR),
                 size=(WIRE_CHAN_W, (WELL_YF + 1.0) - (PICO_Y1 - 1.0), -PLATE_T - FLOOR),
                 op="cut", targets=B))
    # switch cutouts (top ledge) + clip reliefs (plate underside), grouped booleans
    cut_tools, rel_tools = [], []
    for i, (r, c, x, y) in enumerate(key_centers()):
        if (r, c) in BLANKS:
            continue
        cut_tools.append(box(f"cut_{i}", (x - CUTOUT / 2, y - CUTOUT / 2, -1.5),
                             (CUTOUT, CUTOUT, 2.0)))          # Z -1.5 .. 0.5
        rel_tools.append(box(f"rel_{i}", (x - RELIEF / 2, y - RELIEF / 2, -PLATE_T - 0.5),
                             (RELIEF, RELIEF, 2.0)))          # Z -3.5 .. -1.5
    s += cut_tools
    s.append(combine_cut("base", cut_tools))
    s += rel_tools
    s.append(combine_cut("base", rel_tools))
    # Pico mounting bosses (M2 self-tap) at the board hole grid; joined before the USB
    # notch so the notch clips their outboard edges cleanly
    for bx, by in PICO_BOSS_POS:
        s.append(cyl(radius=PICO_BOSS_R, height=PICO_BOSS_H, base=(bx, by, FLOOR),
                     op="join", targets=B))
    pico_pilots = [cyl(f"ppilot_{bx:g}_{by:g}", radius=PICO_BOSS_PILOT_R,
                       height=PICO_BOSS_H, base=(bx, by, FLOOR)) for bx, by in PICO_BOSS_POS]
    s += pico_pilots
    s.append(combine_cut("base", pico_pilots))
    # neck-clamp hinge: narrow the rear into a tongue — set both side walls back
    # (inward) across the FULL height. The lid arms drop straight down alongside and
    # clamp the neck from both sides (no recess to reach into).
    NECK_HALF = X_OUT_HALF - NECK_INSET
    neck_cut = []
    for sx in (1, -1):
        nx0, nx1 = sorted((sx * NECK_HALF, sx * X_OUT_HALF))
        neck_cut.append(box(f"neck_{sx}", (nx0, Y_REAR_OUT, FLOOR),
                            (nx1 - nx0, Y_REAR_EXT_OUT - Y_REAR_OUT, P - FLOOR)))
    s += neck_cut
    s.append(combine_cut("base", neck_cut))
    # neck rear-top relief: chamfer the tongue's rear-top edge so the display's
    # lower-rear corner clears the neck when the lid tilts back (wide opening).
    s.append(step("solid.chamfer",
                  edges=[[0.0, Y_REAR_EXT_OUT, P]], distance=NECK_CHAMFER,
                  body="base", tangent_chain=True))
    # blind M5 pivot hole in the neck's side, opening OUTWARD (visible from the side)
    hinge_tools = []
    for sx in (1, -1):
        x_side  = sx * NECK_HALF                    # neck side face X
        x_blind = x_side - sx * HINGE_HOLE_D        # pilot blind end X
        hx0, hx1 = sorted((x_side, x_blind))
        hinge_tools.append(cyl(f"hhole_{sx}", radius=HINGE_HOLE_R, height=HINGE_HOLE_D,
                               base=(hx0, HINGE_Y, HINGE_Z), axis="X"))
    s += hinge_tools
    s.append(combine_cut("base", hinge_tools))
    # ports: USB notch (right wall) + deck cable port (rear wall, exiting the
    # rear face through the solid hinge neck)
    s.append(box(corner=(X_IN_HALF - 0.5, USB_NOTCH_YC - USB_NOTCH_W / 2, USB_NOTCH_Z0),
                 size=(WALL + 1.0, USB_NOTCH_W, USB_NOTCH_Z1 - USB_NOTCH_Z0),
                 op="cut", targets=B))
    s.append(box(corner=(CABLE_PORT_XC - CABLE_PORT_W / 2, Y_REAR_IN - 0.5, CABLE_PORT_Z0),
                 size=(CABLE_PORT_W, Y_REAR_EXT_OUT - Y_REAR_IN + 1.0, CABLE_PORT_Z1 - CABLE_PORT_Z0),
                 op="cut", targets=B))
    # corner bosses for the lid screws (fused into the two adjacent walls)
    for bx, by in BOSS_POS:
        s.append(cyl(radius=BOSS_R, height=BOSS_H, base=(bx, by, FLOOR),
                     op="join", targets=B))
    # insert pilot holes (from the floor up)
    pilot_tools = [cyl(f"pilot_{bx:g}_{by:g}", radius=BOSS_PILOT_R, height=BOSS_PILOT_D,
                       base=(bx, by, FLOOR)) for bx, by in BOSS_POS]
    s += pilot_tools
    s.append(combine_cut("base", pilot_tools))
    return s

# ---------------- lid ----------------
def lid_steps():
    # bottom lid stops at the neck front (Y_REAR_OUT): the neck is a solid
    # tongue, so there is no cavity to close under it, and clearing it lets the
    # lid's rear corners swing free when the display tilts back (wide opening).
    s = [box("lid", (-X_OUT_HALF, Y_FRONT_OUT, FLOOR - LID_T),
             (2 * X_OUT_HALF, Y_REAR_OUT - Y_FRONT_OUT, LID_T))]
    tools = []
    for bx, by in BOSS_POS:
        tools.append(cyl(f"th_{bx:g}_{by:g}", radius=1.7, height=LID_T + 1.0,
                         base=(bx, by, FLOOR - LID_T - 0.5)))       # M3 clearance Ø3.4
        tools.append(cyl(f"cb_{bx:g}_{by:g}", radius=3.25, height=3.5,
                         base=(bx, by, FLOOR - LID_T - 0.5)))       # counterbore Ø6.5 x 3
    s += tools
    s.append(combine_cut("lid", tools))
    return s

def main():
    os.makedirs(OUT, exist_ok=True)
    import json
    for fname, steps in (("base.json", base_steps()), ("lid.json", lid_steps())):
        path = os.path.join(OUT, fname)
        with open(path, "w") as f:
            json.dump(steps, f, indent=1)
        print(f"{fname}: {len(steps)} steps")

if __name__ == "__main__":
    main()