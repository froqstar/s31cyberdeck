#!/usr/bin/env python3
"""S31 cyberdeck — display top lid (solidcraft CLI). rev 3, 2026-12-13.

Part 2 of the enclosure: the clamshell screen-side half. Houses the Guition
JC1060F570C 7-inch module (datasheet: 181.80 x 113.72 mm, body ~9 mm thick)
on the right; wiring space (keyboard power control + USB host port) on the
left; 5 mm connector clearance behind the module (connectors plug in from
the back). Clamp arms follow the rev-e neck-clamp hinge — rounded stadium
knuckle (R 7) with a centered Ø5.5 hole, extended to the rear end of the lid.

rev 3 changes (2026-12-13) — snug lid + wide tilt-back:
  * underside dropped back to Z0=12.5 (was 15.5): the closed lid now sits
    snug, 0.5 mm above the keycap tops at 12.0. The open-posture neck clash
    that forced the +3 mm raise is resolved on the BASE side instead (neck
    rear-top relief + bottom-lid rear relief, see keyboard_base_gen.py), so
    the screen can stay flush with the underside and the lid stays tight.
  * slab rear-bottom edge chamfered (CHAMFER_LID) so the lid's rear corner
    rolls over the base's rear instead of digging in — opens wide for typing.

Modeled in the closed position, in the base coordinate frame (X centered,
Y=0 at key-field center, Z=0 at grid-plate top). The lid sits above the base:
underside Z=12.5 (0.5 mm above the keycap tops at 12.0).

    solidcraft-cli run case/out/display_lid.json --out case/out/display_lid.stl
"""

import os

# ---------------- parameters ----------------
# slab footprint = base footprint (277.7 x 153.25, extended rearward over the neck)
X_OUT_HALF = 138.85
X_IN_HALF  = 136.35          # inner wall face
WALL       = 2.5
Y_FRONT_OUT = -76.125
Y_REAR_OUT  = 77.125         # rear face above the hinge neck
Y_FRONT_IN  = -73.625
Y_REAR_IN   = 74.625

# vertical: snug closed lid; top wall 2.5
Z0   = 12.5                  # underside (0.5 mm above keycap tops at 12.0)
MOD_T = 9.0                  # module body thickness (datasheet ~9 mm)
CONN_BAND = 5.0              # user spec: 5 mm behind the module for connectors
Z1   = Z0 + MOD_T + CONN_BAND + WALL   # 29.0

# rear-bottom chamfer on the slab (user spec: open wide for typing)
CHAMFER_LID = 4.0            # 45° chamfer on the slab rear-bottom edge

# display module (JC1060F570C: 181.80 x 113.72, display area 155.01 x 86.72)
MOD_W, MOD_H = 181.80, 113.72
MOD_FIT = 0.25               # slip-fit clearance per side
POCK_W = MOD_W + 2 * MOD_FIT
POCK_H = MOD_H + 2 * MOD_FIT
POCK_XR = X_IN_HALF          # pocket right edge (2.5 wall to outer envelope)
POCK_XL = POCK_XR - POCK_W   # -45.95
POCK_Y0, POCK_Y1 = -POCK_H / 2, POCK_H / 2   # module centered in Y
POCK_Z1 = Z0 + MOD_T + CONN_BAND             # 26.5 pocket ceiling

# wiring compartment (left of partition; opens downward)
PART_T   = 2.5
COMP_XR = POCK_XL - PART_T   # -48.45
COMP_XL = -X_IN_HALF         # -136.35
COMP_Y0, COMP_Y1 = Y_FRONT_IN, Y_REAR_IN

# wire pass-through in the partition, at connector-band height
CHAN_W  = 40.0
CHAN_Y0, CHAN_Y1 = -CHAN_W / 2, CHAN_W / 2
CHAN_Z0, CHAN_Z1 = Z0 + MOD_T, POCK_Z1   # 21.5 .. 26.5 (the 5 mm band)

# USB host port opening (left wall) — generic USB-C chassis cutout + clearance
USB_W   = 10.5               # (Y)
USB_H   = 4.0                # (Z)
USB_YC  = 0.0
USB_Z0  = Z0 + 1.0           # 1.0 above the underside
USB_Z1  = USB_Z0 + USB_H

# clamp arms (rev-e neck-clamp hinge): channel X ±(133.85..138.85), width 5.
# arm is 0.25 clear of the tongue side face; outer face flush with envelope.
NECK_SIDE  = 133.85          # tongue side face X (base rev e)
ARM_FIT    = 0.25
ARM_XI     = NECK_SIDE + ARM_FIT   # 134.10 arm inner face
ARM_XO     = X_OUT_HALF            # 138.85 arm outer face (flush)
PIVOT_Y, PIVOT_Z = 65.0, -0.65     # = base neck pivot (docs/case-keyboard-base.md)
KNUCKLE_END_R = 7.0                # rounded tab-end radius, concentric with hole
ARM_Y0     = PIVOT_Y - KNUCKLE_END_R  # 58.0  stadium width 14 = 2 x R, hole centered
ARM_Y1     = Y_REAR_OUT              # 77.125 tab reaches the rear end of the lid
ARM_Z0     = PIVOT_Z                 # -0.65 box starts at pivot height; the
                                     #   semicircular end (R 7 around the pivot)
                                     #   forms the rounded tab
ARM_ZTOP   = Z0 + 0.5                # 0.5 overlap into the slab for a fused join
KNUCKLE_R  = 2.75                    # Ø5.5 for the M5 thumb screw

# M3 heat-set bosses for the 3 mm front plate (bay open side, flush).
# Pilot Ø4.1 (M3, PLA/PETG starting range), depth = insert length + 1 mm
# (~6 mm insert -> 7 mm). Bosses fused 2.0 mm into the two adjacent walls;
# bottom face sits at the plate top so the screws clamp the plate flush.
PLATE_T    = 3.0               # front plate thickness (user spec)
BOSS_R     = 4.0               # Ø8 boss
BOSS_FUSE  = 2.0               # fuse into adjacent walls
BOSS_PILOT_R = 2.05            # Ø4.1 pilot
BOSS_PILOT_D = 7.0             # pilot depth (insert ~6 mm + 1)
BOSS_Z0    = Z0 + PLATE_T      # 15.5 boss bottom face = plate top face
BOSS_Z1    = POCK_Z1           # 26.5 boss top (compartment ceiling)
BOSS_CX_L = COMP_XL + (BOSS_R - BOSS_FUSE)    # -134.35
BOSS_CX_R = COMP_XR - (BOSS_R - BOSS_FUSE)    # -50.45
BOSS_CY_F = Y_FRONT_IN + (BOSS_R - BOSS_FUSE) # -71.625
BOSS_CY_R = Y_REAR_IN - (BOSS_R - BOSS_FUSE)  # 72.625
BOSS_POS = [(BOSS_CX_L, BOSS_CY_F), (BOSS_CX_R, BOSS_CY_F),
            (BOSS_CX_L, BOSS_CY_R), (BOSS_CX_R, BOSS_CY_R)]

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

# ---------------- part ----------------
def lid_steps():
    s = []
    # 1. slab
    s.append(box("lid", (-X_OUT_HALF, Y_FRONT_OUT, Z0),
                 (2 * X_OUT_HALF, Y_REAR_OUT - Y_FRONT_OUT, Z1 - Z0)))
    # 2. clamp arms: stadium tab = box (from pivot height up, 0.5 overlap into
    #    the slab) + knuckle cylinder concentric with the hole; extended to the
    #    rear end of the lid. The pocket cut trims intrusion into the pocket.
    for sx in (1, -1):
        x0, x1 = sorted((sx * ARM_XI, sx * ARM_XO))
        s.append(box(f"arm_{sx}", (x0, ARM_Y0, ARM_Z0),
                     (x1 - x0, ARM_Y1 - ARM_Y0, ARM_ZTOP - ARM_Z0),
                     op="join", targets=["lid"]))
        s.append(cyl(f"knuckle_{sx}", radius=KNUCKLE_END_R, height=x1 - x0,
                     base=(x0, PIVOT_Y, PIVOT_Z), axis="X", op="join", targets=["lid"]))
    # 3. rear-bottom chamfer on the slab (between the arms) so the lid's rear
    #    corner rolls over the base rear — opens wide for typing. Applied to
    #    the fused lid body; the arm ends are outboard (X ±134.1..138.85) so the
    #    chamfer only touches the exposed slab edge (X -134.1..134.1).
    s.append(step("solid.chamfer",
                  edges=[[0.0, Y_REAR_OUT, Z0]], distance=CHAMFER_LID,
                  body="lid", tangent_chain=True))
    # 4. display module pocket (right), opens downward; module sits at the
    #    pocket bottom, CONN_BAND clearance behind it (above, closed frame)
    s.append(box(corner=(POCK_XL, POCK_Y0, Z0),
                 size=(POCK_W, POCK_H, POCK_Z1 - Z0), op="cut", targets=["lid"]))
    # 5. wiring compartment (left), opens downward
    s.append(box(corner=(COMP_XL, COMP_Y0, Z0),
                 size=(COMP_XR - COMP_XL, COMP_Y1 - COMP_Y0, POCK_Z1 - Z0),
                 op="cut", targets=["lid"]))
    # 6. M3 heat-set bosses for the flush 3 mm front plate; bottom face at the
    #    plate top, pilots open downward into the compartment
    for i, (bx, by) in enumerate(BOSS_POS):
        s.append(cyl(f"boss_{i}", radius=BOSS_R, height=BOSS_Z1 - BOSS_Z0,
                     base=(bx, by, BOSS_Z0), axis="Z", op="join", targets=["lid"]))
    # 7. cut tools
    tools = [box("chan", (COMP_XR - 0.5, CHAN_Y0, CHAN_Z0),
                 (PART_T + 1.0, CHAN_W, CHAN_Z1 - CHAN_Z0))]
    tools.append(box("usb", (-X_OUT_HALF - 0.5, USB_YC - USB_W / 2, USB_Z0),
                     (WALL + 1.0, USB_W, USB_H)))
    # arm knuckle holes (axis X, through both arms), aligned to the neck pivot
    for sx in (1, -1):
        hx0 = sx * (ARM_XI - 0.1)
        hx1 = sx * (ARM_XO + 0.1)
        x0, x1 = sorted((hx0, hx1))
        tools.append(cyl(f"khole_{sx}", radius=KNUCKLE_R, height=x1 - x0,
                         base=(x0, PIVOT_Y, PIVOT_Z), axis="X"))
    # boss pilots (M3 heat-set), open downward at the boss bottom face; extend
    # 0.5 below the face
    for i, (bx, by) in enumerate(BOSS_POS):
        tools.append(cyl(f"pilot_{i}", radius=BOSS_PILOT_R,
                         height=BOSS_PILOT_D + 0.5,
                         base=(bx, by, BOSS_Z0 - 0.5), axis="Z"))
    s += tools
    s.append(combine_cut("lid", tools))
    return s

def main():
    os.makedirs(OUT, exist_ok=True)
    import json
    steps = lid_steps()
    path = os.path.join(OUT, "display_lid.json")
    with open(path, "w") as f:
        json.dump(steps, f, indent=1)
    print(f"display_lid.json: {len(steps)} steps")

if __name__ == "__main__":
    main()