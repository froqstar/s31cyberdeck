# Display top lid — requirements & model

> **Rev 4 (2026-12-17):** redesign underway — two-material split, TPU frame (~5 mm) + PETG
> panels with M3 heat-set inserts. Spec: `case-rev4-frame-panels.md`. This doc describes the
> rev-3 model below.

Part 2 of the deck enclosure: the clamshell screen half. Model: `case/display_lid_gen.py`
(one Python generator → solidcraft JSON steps → `case/out/display_lid.stl`). Never hand-edit
the JSON. Companion to `case-keyboard-base.md` (part 1); coordinates are the **base
coordinate system in the CLOSED position** (X centred, Y=0 at key-field centre, Z=0 at grid-plate
top), so the lid sits above the base: underside **Z=12.5** — snug, 0.5 mm above the keycap tops
(12.0) and 1.5 mm above the border plane (P=11).

## Rev 3 changes (2026-12-13)

1. **Lid snug again** (underside Z0 15.5 → 12.5). The rev-2 +3 mm raise was a workaround for the
   display's lower-rear corner cutting through the neck when opened. Rev 3 fixes the clash on the
   **base side** instead — 10 mm neck rear-top relief + bottom lid shortened to the neck front (see
   `case-keyboard-base.md`) — so the lid drops back to snug: underside 0.5 mm above the keycap tops,
   with a 4 mm chamfer on the slab's rear-bottom edge (`CHAMFER_LID`) so the rear corner rolls over
   the neck.
2. **Opening posture verified (sweep about the pivot):** the lid opens cleanly to **~96.75°**; past
   that the lid's own flat underside (rear of the pivot) grazes the neck's chamfered rear at ≤0.25 mm.
   User confirmed ~96.75° is enough for typing and the underside stays solid. A true ~180° fold-back
   is not achievable with this pivot (the lid would sit ~130 mm behind the base) — declined.
3. Carried from rev 2: clamp arm extended to the lid's rear end (`ARM_Y1`=77.125) and the M3
   heat-set bosses for the flush 3 mm front plate.

## Component inputs (sourced)

> **Note (2026-12-18):** structure diagram pulled from Guition's official resource ZIP
> (`JC1060F570C_I_W_Y.zip` → `3-Structure_Diagram/`) and added to `vendor/`:
> `vendor/JC1060F570C_I_W_Y.pdf` (top/side/bottom views, dimensioned) + `.dwg` (native CAD).
> Mounting holes are dimensioned there (bottom view) — see table below.

| Component | Dimension | Value | Source |
|---|---|---|---|
| JC1060F570C module | outline | **181.80 × 113.72 mm** | vendor spec sheet `vendor/JC1060F570C_I_W_Y Specifications-EN.pdf`, Product parameters |
| JC1060F570C | display area | 155.01 × 86.72 mm | same sheet |
| JC1060F570C | thickness | body **~9 mm** (screen section labelled ~8 mm) | same sheet, Product Size drawing |
| JC1060F570C | mounting holes | 4× **Ø2.00**, centres **(±83.00, ±49.50)** from module centre — insets 7.90 from the short edges, 7.36 from the long edges (166.00 / 99.00 = hole-to-hole spans) | structure diagram `vendor/JC1060F570C_I_W_Y.pdf`, Bottom view |
| JC1060F570C | stack height | overall **20.38** incl. protruding connectors (side-view chain 16.38 / 8.00 / 8.38 / 5.00 / 4.00 — cross-check against the ~9 mm body figure) | same diagram, Side view |
| JC1060F570C | connectors | on the PCB edge/back (USB-C ×2, TF socket, battery, UART0, I2C, Ethernet, FPC ×2) | same sheet, Interface Description (back view) |
| M5 thumb screw | pivot | Ø5.5 clearance through the arm; threads into the neck insert | `case-keyboard-base.md` rev-e hinge |
| M3 heat-set insert | front plate | pilot **Ø4.1** (PLA/PETG start range), depth = insert length + 1 mm | `solidcraft-cad` heat-set reference |

Mounting holes for the display module are dimensioned in the structure diagram (4× Ø2.00,
symmetric, see table); the spec sheet itself still has none. Retention design can use them
(M2-class screws) — see open items.

## Layout (closed position)

- **Slab:** 277.7 (X) × 153.25 (Y) × 16.5 mm, Z 12.5…29.0 — same footprint as the base,
  extended rearward over the hinge neck. Walls 2.5 mm. Top face flat.
- **Display pocket (RIGHT):** 182.30 × 114.22 mm (module + 0.25/side), X −45.95…+136.35
  (right edge 2.5 mm inside the envelope), Y centred (−57.11…+57.11). Opens **downward**
  (toward the keys when closed), depth 14.0 mm: module nominal 9.0 fills Z 12.5…21.5 with its
  screen flush at the underside plane; **connector band Z 21.5…26.5 = 5.0 mm** behind the
  module (user spec: connectors plug in from the back side — the band sits on the module's
  PCB side, reachable from the left compartment through the wire channel).
- **Wiring compartment (LEFT):** 87.9 mm wide (X −136.35…−48.45), full inner depth
  (Y −73.625…+74.625), opens downward, same 14.0 mm depth (Z 12.5…26.5). Houses the keyboard
  power control and the USB host port. Separated from the pocket by a 2.5 mm partition
  (X −48.45…−45.95).
- **Wire channel:** 40 mm wide (Y −20…+20) through the partition at connector-band height
  (Z 21.5…26.5) — wires run from the compartment to behind the module's connectors.
- **USB host port opening:** left wall (−X), 10.5 (Y) × 4.0 (Z) at Y 0, Z 13.5…17.5 —
  generic USB-C chassis opening + clearance. Position is an assumption (see open items).
- **Slab rear-bottom chamfer:** 4 mm at 45° (`CHAMFER_LID`), from (Y 73.125, Z 12.5) to
  (Y 77.125, Z 16.5), applied between the arms (X −134.1…134.1) so the lid's rear corner rolls
  over the neck when it tilts back.

## Clamp arms (rev-e neck-clamp hinge)

Per `case-keyboard-base.md`: the arms drop into the 5 mm channels beside the rear neck and
clamp it; the M5 thumb screw is the pivot pin.

- Arms: X ±(134.1…138.85), 4.75 mm thick, **0.25 mm clear of the tongue side faces**
  (±133.85), outer face flush with the envelope.
- **Tab reaches the rear end** (rev 2): box Y 58…77.125 — the rear face is flush with the
  lid's rear face (Y=77.125). Front face 0.89 mm behind the pocket opening (57.11) so the
  module inserts unobstructed.
- **Rounded knuckle:** the tab end is a **stadium/paddle** — a semicircular lower end,
  **R 7 centred on the hole** (pivot Y 65) → the Ø5.5 hole sits in the tab end with equal
  material all round (4.25 mm wall). The stadium spans Y 58…72 (2×R7 about the pivot); the
  box continues rearward to 77.125 beyond the knuckle.
- Arm Z −7.65…13.0: box from the pivot height (−0.65) up with a 0.5 mm overlap into the slab
  (`ARM_ZTOP`=13.0, pocket cut follows the join); knuckle cylinder (axis X, R 7, centre = hole
  centre) fused below → semicircular end down to −7.65.
- Knuckle holes: Ø5.5 through, axis X, centre (Y 65, Z −0.65) = neck pivot → the thumb screw
  aligns with the M5 insert in the neck.
- Screw heads: not detailed — the arm outer face is flush, so heads either protrude or need a
  counterbore; decide with the actual thumb screws (open item).

## M3 heat-set bosses + 3 mm front plate (rev 2, carried)

The wiring bay's open (underside) face gets a **3 mm plate**, screwed on with M3 heat-set
inserts (user spec). Four bosses at the bay corners:

- Boss Ø8 (R 4.0), **fused 2.0 mm into the two adjacent walls** (locally thickened so the
  insert has ≥3 mm of surrounding material — the heat-set reference rule). Centres
  (−134.35, −71.625), (−50.45, −71.625), (−134.35, +72.625), (−50.45, +72.625).
- Pilot **Ø4.1 × 7.0 deep** (M3, PLA/PETG starting range; depth = ~6 mm insert + 1 mm),
  opening **downward** into the bay. Boss bottom face sits at Z=15.5 = plate top, so the
  screws clamp the plate flush against the boss bottoms; boss top at Z=26.5 (bay ceiling).
- **Front plate:** 3.0 mm thick, sits Z 12.5…15.5 — outer face **flush with the underside
  plane**, recessed into the bay opening. Screw heads are below the plate (protrude under the
  underside or need counterbores — open item, decide with the actual screws).

## Print notes

- Print **top face down** (Z=29.0 on the bed): both pockets open upward → clean vertical walls,
  no support inside the pockets; the connector-band ceiling and the wire-channel roof bridge
  over the compartment/pocket openings — enable support under them if the slicer needs it.
- Arms point up when printed top-down: ≈20.65 mm tall × 4.75 mm thick with the rounded tab end,
  fine without support; the Ø5.5 knuckle holes sag slightly at the top of the hole —
  acceptable or add a teardrop if preferred.
- The bay's M3 pilots open downward (into the bay) — printed top-down they are vertical holes
  in the boss, no support needed.
- The slab's 4 mm rear-bottom chamfer is a short 45° feature — prints without support.
- Volume ≈ 229.5 cm³ → ≈ 296.1 g at PLA density (1.29 g/cm³).

## Assembly

1. Print lid; heat-set 2× M5 inserts into the neck pivot holes (from the sides, part 1).
2. Heat-set 4× M3 inserts into the bay-corner bosses (from below, into the Ø4.1 pilots).
3. Drop the display module into the pocket (screen toward the underside plane) — retention TBD
   (tape now; bosses after measuring the module's real mounting holes).
4. Wire: USB host port + keyboard power control in the left compartment; wires reach the
   module's back-side connectors through the 40 mm channel in the partition.
5. Screw the 3 mm front plate onto the bay bosses (M3), flush with the underside.
6. Hang the lid on the 2× M5 thumb screws through the arm knuckles into the neck inserts.

## Open items / assumptions

- **Module retention:** hole data now available (structure diagram: 4× Ø2.00 at
  (±83.00, ±49.50) from centre); pocket is a slip fit (0.25/side) — add bosses/screws off
  these positions, verify against the physical module.
- **"5 mm behind the display" interpreted as** the band on the module's PCB side (Z 21.5…26.5
  in closed coords), reachable from the left compartment. If it instead meant 5 mm behind the
  module in Y (toward the hinge), move the band accordingly.
- **USB host port position:** assumed left wall, centred. Move the cut if the port should face
  front/rear.
- **Front-plate screw heads:** plate is flush with the underside; heads protrude below or need
  counterbores — decide with the actual M3 screws.
- **Opening posture:** ~96.75° is the verified limit before the lid's flat underside grazes the
  neck's chamfered rear (≤0.25 mm). User accepted this for typing. If more tilt is ever wanted,
  the next step would be relieving the lid's underside over the hinge zone (a recess in the lid
  bottom), trading a little bottom stiffness. Bottom lid touches only at 179–180° (0.25 mm) —
  relevant only for a full fold-back, which this pivot cannot do; left as-is.
- **Deck link cable** (base rear port → module CN2 UART0/power) is not routed in this rev —
  the module sits deep in the pocket; cable entry needs a cutout once CN2's exact edge is
  confirmed on the physical board.
- Reed switch / rail-switch wiring between lid and base is not modelled (part 1's rear port
  carries UART0 + power; any extra lid↔base wiring needs a pass-through near the hinge).

## Model status (2026-12-13, rev 3)

- `case/out/display_lid.stl` + `case/out/display_lid.json` built via solidcraft-cli 0.62.0
  (**21 steps**: slab, 2× arm box + 2× knuckle cylinder, rear-bottom chamfer, pocket/compartment
  cuts, 4× boss joins, channel/USB/2× knuckle-hole/4× pilot cuts).
- **Single closed body**, volume **229.5 cm³** (≈296.1 g @ 1.29 g/cm³), no open bodies skipped.
- Verified (binary-STL vertex probes + kinematic sweep):
  - bbox **277.7 × 153.25 × 36.65** (X ±138.85, Y −76.125…+77.125, Z −7.65…+29.0).
  - pocket / compartment / wire channel / USB / both knuckle holes / all 4 M3 pilots: all open.
  - tab rear face flush at **Y=77.125**; slab rear-bottom chamfer from (Y 73.125, Z 12.5) to
    (Y 77.125, Z 16.5).
  - **sweep about the pivot (Y 65, Z −0.65):** no contact to **96.75°**; beyond that the lid's flat
    underside (rear of pivot) grazes the neck's chamfered rear at ≤0.25 mm; bottom lid touches only
    at 179–180° (0.25 mm). See `case-keyboard-base.md` for the neck relief that enables this.
- Renders: `case/renders/dl_under.png`, `dl_iso.png`, `dl_sideA.png`, `dl_rearA.png` — **rev 3
  geometry** (snug Z0=12.5 underside, rear-bottom chamfer, M3 bosses). Assembly views
  `asm_closed.png` / `asm_open.png` (lid open ~96°, software-rendered, not sectioned).