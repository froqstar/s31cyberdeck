# Keyboard base case — requirements & model

Part 1 of the deck enclosure: the keyboard base (switch grid + battery + RP2040).
Display/compute enclosure is a separate part (later). Model: `case/keyboard_base_gen.py`
(one Python generator → solidcraft JSON steps → `case/out/*.stl`). Never hand-edit the JSON.

## Component inputs (sourced)

| Component | Dimension | Value | Source |
|---|---|---|---|
| Cherry MX | key pitch | 19.05 mm | Cherry ML/MX datasheet (KapyCAD, cross-checked vs MX2A) |
| Cherry MX | plate cutout | 14.0 × 14.0 mm, ±0.05, corner R ≤ 0.3 | Cherry (KapyCAD; sparkfun MX Series PDF: 0.551 in) |
| Cherry MX | plate thickness at cutout | 1.5 ± 0.1 mm (switch clips spring open below it) | Cherry (+0.1); ai03/community plate guides |
| Cherry MX | top housing above plate top | 6.6 mm | Cherry, MX2A (KapyCAD) |
| Cherry MX | stem above housing | 3.6 mm → stem top **10.2 mm above plate top** | Cherry MX2A (KapyCAD; tinkerduck: 10.0–10.25 across brands) |
| Cherry MX | housing below plate top | 5.0 mm (plate top → PCB seat) | Cherry MX2A (KapyCAD) |
| Cherry MX | pins below plate top (uncut) | 8.3 mm deepest | tinkerduck / Cherry (3.3 mm lower projection) |
| Cherry MX | travel | 4.0 mm (pre 2.0) | Cherry MX2A |
| Keycap | Cherry-profile body height | ~9.4 mm (OEM 11.9, DSA 7.6) → cap top ≈ **12 mm above plate top** (assumption) | Das Keyboard / keycapspecs family chart; telcontar Cherry schema |
| Pi Pico | board | 51 × 21 mm, PCB 1 mm, overall height ~4.2 mm | Pico datasheet Figure 3 (pip-assets mirror); sargineer |
| Pi Pico | micro-USB | at top (short) edge, **overhangs it 1.3 mm** | Pico datasheet §2 ("overhanging the top edge"); Fig.3 "1.3 (typ)" |
| Pi Pico | mounting holes | 4× Ø2.1 mm, centers 2.0 mm from each short edge, 4.8 mm from each long edge (pattern 47.0 × 11.4) | Fig.3 (11.4 spacing) + sargineer transcription |
| 18650 | size | Ø18 × 65.0 mm nominal; real cells up to Ø18.4–18.6 / 65–65.2 (unprotected); protected ≈ 69 mm | Wikipedia 18650; thecellreference (Ø18.4/65) |
| M3 heat-set insert | printed pilot hole | Ø4.0–4.2 mm (PLA/PETG start range) | insertguide.com M3 guide |

Design envelope used: cutout 14.1 (14.0 + 0.1 printer allowance, KapyCAD recipe);
cell envelope Ø18.5 × 65.2 (**unprotected flat-top cells only** — protected cells ≈69 mm do not fit).

## Key grid

- 14 × 5 ortholinear, 19.05 mm pitch, layout per `docs/design.md` rev 2 (2026-12-09):
  62 keys + 8 blank cells (row 3 col 14; row 5 cols 3–6 and 9–11). Blank cells stay SOLID.
- **Orientation (2026-12-12):** row 5 (split spacebar) is the FRONT row at the palm rest;
  row 1 (number row, continuous 14 keys) is the REAR row. (First build had this flipped.)
- Switches snap into the grid plate from above (plate-mount style): top 1.5 mm carries the
  14.1 mm cutout (the clip catch ledge); below it a 15.0 × 15.0 mm relief pocket 1.5 mm deep
  leaves room for the molded clips to spring open (KapyCAD printed-plate recipe).
- Grid plate 3.0 mm thick — it is the **well floor** (top face at Z=0), not the case top.
- Under the grid: switch housings reach 5.0 mm below plate top, uncut pins 8.3 mm. Interior
  below the plate = 9.3 mm (floor −12.3 → plate underside −3): pins occupy −8.3…−3, leaving
  **4.0 mm wire clearance** (`WIRE_CLEAR`) for the 124 hand-soldered joints + fan-out
  (62 × 2 pins; 14 cols + 5 rows + UART TX = 20 RP2040 GPIO). Raise `WIRE_CLEAR` for more room.

## Recessed keys (rev 2 — replaces the old raised rim)

Keys are **recessed into the base**: a well (tray) is milled down from the top plane P to the
plate top (Z=0). The well inner face sits 0.5 mm outside the key-field boundary. A **border
frame** around the well and the **palm-rest strip** in front are all flush at the same top plane
P. Only the keycap protrudes above that plane: **cap top = P + 1.0 mm** (`PROTRUDE`).

- `CAP_TOP = 12.0` mm (cap top above plate top — Cherry-profile assumption, see table) and
  `P = CAP_TOP − PROTRUDE = 11.0` mm. With Cherry-profile caps the keycap stands 1 mm proud of
  the border/palm rest; the switch stem/housing sit inside the well.
- If a different cap family is used, set `CAP_TOP` to its real height above the plate (OEM ≈ 14,
  DSA ≈ 10) and the well depth / border plane follow automatically.
- No interior ribs between key rows (removed per spec) — the well floor plate bridges unsupported.

## Case

- Outer: 277.7 (W, X) × 129.25 (D, Y) × **23.3 mm** (base height, Z −12.3…+11.0) + 5.0 mm lid.
  Walls 2.5 mm. Origin: X centered, Y=0 at key-field center, Z=0 at plate top (down = negative).
- Well: inner face ±133.85 (X), −48.125…+48.125 (Y); recessed from P=11 down to plate top 0
  (well depth 11 mm). Border frame + palm rest flush at P=11.
- Front strip (palm rest): bay pocket 197.6 × 19.0 mm (Y −73.125…−54.125) opens downward,
  ceiling 6.7 (= palm-rest slab underside, slab 6.7…11 = 4.3 mm thick). Cells centered
  X −127.6…+70, axis Y −63.625, axis Z −3.05. 3× 18650 end-to-end (195.6 + 2×1.0 end gaps).
- Pico: front strip right, pocket X +74…+136.35, Y −73.625…−51.625 (22.0 wide = board 21 +
  0.5/side), opens downward. Board centered at (110.85, −62.625) so its micro-USB edge meets the
  right inner wall face.
- **Pico retention (rev 3):** 4 molded bosses Ø5.0 × 4.0 high (floor −12.3 → top −8.3) with
  Ø1.6 pilots (M2 self-tap) on the board's datasheet hole grid (47.0 × 11.4; centers ±23.5 X /
  ±5.7 Y from board center). The board sits on the bosses at Z −8.3…−7.3, screwed down with 4×
  M2 — the boss grid + pocket guarantee USB alignment.
- **micro-USB** faces the right wall (+X); wall notch 12 mm (Y) × 9.3 mm (Z, −12.3…−3.0) at
  Y −62.625 gives USB/flashing access with the case closed (raised so the USB on the bosses lines
  up; the notch clips the outboard edge of the two right bosses).
- Rear wall: cable port 14 mm (X) × 8 mm (Z) at X 0 — deck UART/power link
  (JC1060F570C CN2 side is MX1.25 4-pin; port is generic).
- Bottom lid: full area, 277.7 × 129.25 × 5.0 mm, 4× M3 through Ø3.4 + counterbore Ø6.5 × 3.0
  from the bottom face (M3 SHCS head 3.0 mm → flush, flat bottom). Screws M3×8 SHCS into
  heat-set inserts (pilot Ø4.1 × 7.0 deep) in 4 corner bosses Ø8.0 × 10.0 high (from floor,
  top −2.3), centers **(±134.35, −71.625)** and **(±134.35, +49.0)**, fused 2.0 mm into the two
  adjacent walls. ≥4 screws per spec.

## Wiring route (matrix fan-out)

19 matrix lines (14 columns + 5 rows) + UART TX run from the switches to the Pico:

- Switch pins hang into the well interior (Z −8.3…−3); the 124 joints + fan-out live in the
  4.0 mm wire-clearance band (floor −12.3 → plate underside −3).
- The fan-out collects at the front border wall and crosses it through a **40 mm wide × 9.3 mm
  tall doorway** (X 90.85…130.85, centered on the Pico) cut in that wall (Y −51.625…−48.125),
  joining the well interior to the Pico pocket — the ≥3 cm pass-through requested 2026-12-12.
- Wires enter the pocket from its rear wall and reach the board pins (rows along the board's long
  edges) for hand-soldering. The doorway is below the plate/palm-rest top, so the palm rest stays
  intact.

## Print notes

- Print **open-side-down** (floor on the bed), well/border up. All walls and the well floor are
  vertical features. **The well-floor plate bridges the open interior with no row ribs** (removed
  per spec) — enable support under the plate, or accept mild sag in the plate grid between cutouts.
- 62 cutouts + 62 reliefs + 4 pilots + 2 port notches: vertical, no support needed.
- Lid prints flat, counterbores up. No supports.

## Assembly order

1. Print base + lid; heat-set 4× M3 inserts into the corner bosses (from below).
2. Snap 62 switches into the grid from above (base right-side up).
3. Solder the 124 switch joints (62 × 2 pins) from below (open bottom); fan out to the Pico
   position in the front strip. (Diode-less matrix per design.md — 2-key chords never ghost.)
4. Place the Pico on the lid floor (tape), route wires; battery: 3 cells butted end-to-end in the
   bay, leads exit the bay ends into the wire space.
5. Close the lid (4× M3×8 SHCS). Bottom stays flat on the desk.
6. Deck link: cable through the rear port to the JC1060F570C CN2/UART header.

## Open items / assumptions

- **Cap height assumption**: `CAP_TOP = 12.0` (Cherry profile). Set it to the real cap family's
  height above the plate to match the 1 mm protrusion exactly.
- **Protrusion reading**: "only the keycap −1 mm sticks out" implemented as cap top = border/palm
  rest + 1.0 mm (cap stands 1 mm PROUD). If you meant the cap sits 1 mm *below* the border, set
  `PROTRUDE = −1.0`.
- Battery access requires lid removal (full-area lid per spec).
- Pico flashing: via the right-wall USB notch, or before assembly.
- 3S pack + buck + charge management = separate electrical design (not modeled).
- Keycaps not modeled; switches + caps sit in the well.

## Model status (2026-12-12, rev 3)

- `case/out/keyboard_base.stl` + `case/out/keyboard_lid.stl` built via solidcraft-cli 0.62.0
  from `case/keyboard_base_gen.py`.
- Verified: base bbox 277.7 × 129.25 × 23.3 mm, Z −12.3…+11.0; lid bbox 277.7 × 129.25 × 5.0,
  Z −17.3…−12.3. 4 Pico bosses confirmed (annulus R0.8–2.5 at Z −8.3, pilot holes at the floor);
  wire doorway open (0 material inside its volume); lid counterbores open on the bottom face.
- Renders: `case/renders/` (top, iso, underside, Pico-pocket close-up, lid bottom).