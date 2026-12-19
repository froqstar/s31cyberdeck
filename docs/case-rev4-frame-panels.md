# Case rev 4 — two-material frame + panels (spec note, 2026-12-17)

Redesign direction, recorded before modeling. Each clamshell half is a **sandwich**: a TPU
frame with PETG panels closing it.

- **Frame** — TPU (impact resistance), **5 mm** visible strength, **covering all edges and
  corners** of the half (full-height bumper). May be locally **thicker** where heat-set
  inserts need material.
- **Panels** — PETG, **inset 5 mm** (the frame width) inside the bumper:
  - **Keyboard half:** bottom panel + **middle panel = switch grid plate** (snap-fit
    cutouts); keycaps protrude through it.
  - **Display half:** top panel + bottom panel (key side). Bottom panel **replaces the
    3 mm bay plate**. Inset cleanly there (room around the display pocket).
- **Base grows** (user, 2026-12-17): outer **287.7 × 145.75** (X ±143.85, Y −81.125…+64.625;
  rear extended one lid thickness past the keyboard cutout for the hinge) so the inset
  panels (**277.7 × 129.25** = old footprint) and their screw bosses fit.
  Frame = full-height bumper Z −17.3…11 around the bottom panel; panels flush at Z −17.3.
- **Edges:** every outer edge of frames and panels **chamfered 2 mm**.
- **Attachment:** M3 heat-set inserts + screws; locations per panel below.

Everything else carries over from the current model (`case-keyboard-base.md`,
`case-display-lid.md`): key grid, battery bay, Pico pocket, ports.

## Hinge (2026-12-17) — base-side arms, 5 mm, flush, plain holes

Replaces the rev-e neck-clamp hinge and the first rev-4 arm idea (16.5 mm posts to
Y +68.25 — too thick, past the body):

- **Base has the arms** (not the lid): two **5 mm** plates inline with the side walls
  (X ±138.85…143.85, flush with the outer face), rear face flush with the base rear
  (**Y 64.625** = keyboard cutout + one lid thickness) — nothing extends past the body.
- Arms rise from the rear border (Z 11) to **Z 29**, **Y 48.125…64.625 (16.5 deep = lid
  thickness)**; pivot mid-depth **Y 56.375, Z 20.75**. Plain Ø5.5 holes — no inserts in
  the base. The lid tongue (±138.6) drops between them; **M5 inserts live in the lid
  tongue** (pilots Ø6.5 × 9 open outward); M5×14 thumb screws from outside.
- **No lift-to-open clearance needed:** the tongue pivots inside the arm gap; the lid
  underside stays snug over the keys (Z0 = 12.5). Rev-3 workarounds (neck tongue, 10 mm
  relief, lid rear chamfer) superseded. Lid ends at the hinge — shorter than 153.25 deep.

## Decisions (2026-12-17)

- **Bottom-panel screws:** 4× M3×8 at **(±135.35, −72.625)** and **(±135.35, 49.625)** —
  inside the inset panel, clear of bay/pocket/key field. Front pair: pilots straight into
  solid strip; rear pair: Ø8 × 9.3 bosses fused into the side strip (bridge the well
  corner), pilots Ø4.1 × 7 from the bottom. Panel gets M3 clearance + counterbores.
- **Grid plate**: see Corrections round 2 #3 (recessed Z −3…0, longer than the keyboard
  cutout, screwed from below through the bottom panel into the frame above; no screws in
  the key area). Supersedes Corrections #1-round-1.
- **Pico pocket** X 74…131.35, open downward only; see Corrections #1 (bosses from the
  ceiling, screws from below, no external USB).
- **Base depth:** wire space (−12.3…−3) fits the plate bosses (down to −11); deepen the
  floor only if longer inserts are ever needed.

## Lid built (2026-12-17)

LidFrame (TPU) Z 12.5…29, outer 287.7 × 145.75; rear tongue ±138.6 drops between the
base arms (0.25 clear of arm inner faces), pivot pilots Ø6.5 × 9 open outward at the
tongue side faces (**Y 56.375**, Z 20.75) — M5 inserts live here, plain Ø5.5 holes in the
base arms. Display pocket (182.3 × 114.22, right, centred in lid interior Y −68.61…45.61)
and wiring compartment (left) cut through the top; TopPanel / BottomPanelL (PETG 3,
276.7 × 123.25) sit flush in 3 mm seats cut in the frame, 4× M3×8 each into Ø8 bosses
(Z 21…26 / 15.5…20.5, pilots Ø4.1 × 5) at (±136.35, −73.625 / 45.625), rear bosses
trimmed clear of the arm zone. USB host port in the left wall; wire channel through the
partition at the connector band.

## Build status (2026-12-17, rev 11)

Well open through (no key floor): `case/cyberdeck-rev4.sc` — Frame (251.6 cm³),
GridPlate (45.7, Z 1…4), BottomPanel (187.2), LidFrame (147.7), TopPanel (102.1),
BottomPanelL (39.7). All closed, `inspect.interference` 0.

## Corrections (2026-12-17, user review of the first rev-4 build)

1. **Pico**: must NOT be visible from the top (slab opening removed). Board inserted
   **from the bottom** into the pocket; mounting bosses hang from the **top side of the
   frame** (pocket ceiling), pilots open downward, M2 screws up from below through the
   board. **No external USB access** for the Pico — notch removed; pocket stays closed
   on all sides except the bottom.
2. **Grid plate**: card answer **plate wider than well** (overlaps the front/rear frame
   strips on top). Built: plate 267.3 × 104 × 3 at Z 8…11, **flush with the border plane**;
   4× M3×10 at (±60, ±50) — outside the key area — heads in counterbores on the strips,
   inserts in the frame floor (pilots Ø4.1 × 7 from the recess bottom down). Plate seats
   on the recess floor (Z 8). **Deviation flagged:** screws run from the TOP; from below
   is unreachable — the floor is 20.3 mm deep between panel and plate. (First build had it
   resting on a lip inside the well and tied to the bottom panel — wrong.)
4. **Hinge width**: base rear extends beyond the keyboard cutout by **one lid thickness
   (16.5)** → base rear face Y = 48.125 + 16.5 = **64.625**; hinge arms as wide (in Y) as
   the lid is thick: arms Y 48.125…64.625, pivot mid-depth Y 56.375, Z 20.75. Open-state
   intent: display bottom edge starts right where the keyboard ends.
5. **Hinges cut off**: the 2 mm chamfers / rear cuts chopped the arms — rebuild arms after
   chamfers (or exclude arm zone), verify arms survive every cut.

## Corrections round 2 (2026-12-17, user review of rev-4 build 2)

1. **No panel chamfers.** Panels (bottom panel, lid top/bottom panels) stay square-edged.
2. **Chamfers are the LAST step**, after every feature of the body. The base left/right
   TOP-edge chamfers undercuts the hinge arms (arms sit on exactly that edge) → base top
   chamfer = FRONT edge only; bottom loop chamfered; lid loops chamfered last, no panels.
3. **Grid plate recessed + screwed from the BOTTOM**: plate Z −3…0 (top 11 below the
   border plane — room for keys above and switch bodies below); plate **longer than the
   keyboard cutout** (Y ±52 vs cutout ±48.125) so its front/rear edges sit in frame
   channels **from below** (channels Y ±48.125…52.25, Z −12.3…0, open downward); plate
   top contacts the channel ceiling (Z 0) and locates; 4× **M3×20** up through
   counterbores in the bottom panel (heads hidden underneath) through the plate into
   M3 inserts in the frame above the plate (pilots Ø4.1 × 7 from Z 0 up). **No screws
   in the key area.**

## Corrections round 3 (2026-12-17, user review of rev-4 build 3)

1. **Base side chamfers stay** — applied as the LAST step, after the hinge arms are
   modelled: bottom loop + all four top edges (front/rear/left/right) chamfered 2 mm;
   arms already joined → no undercut.
2. **Bottom panel extends to the rear**: Y −75.925…59.425 (inset 5 from the new rear
   face Y 64.625), corner screws unchanged at (±135.35, 49.625).
3. **No grid-plate screw holes in the bottom panel.** Plate screws run from below into
   the frame pilots above the plate; heads sit in the channel void under the plate
   (assembly: plate + screws first, panel last) — panel is solid there, nothing visible.
4. **Hinge rounded on top** (side view): R4 fillet on both arm top edges (tongue corner
   grazes the arm top-front corner at 90° open) + rotational relief: pivot-axis scoop
   R12.2 (X −138.65…138.65, between the arms) through the frame rear top — the tongue's
   rear-bottom corner dips to Z 9.08 mid-swing, below the Z 11 rear strip.

## Corrections round 4 (2026-12-17, user review of rev-4 build 4)

1. **Hinge top = one continuous round** (not corner fillets): arm = square section up to
   pivot Z 20.75 + barrel **R8.25 about the pivot axis** — one continuous cylindrical top
   the lid rotates around. R8.25 = half arm depth and half lid thickness; top peak Z 29.
2. **TopPanel display opening**: pocket footprint (182.3 × 114.22) cut through the panel;
   an 8 × 8 corner tab at the rear-right keeps the (136.35, 45.625) screw anchored.
3. **Battery retention = bottom panel**: batteries lie in the bay on the bottom panel;
   bay depth 19 (= battery dia) from the panel top face (Z −12.3) to the ceiling (Z 6.7) —
   panel clamps them, ceiling locates. Already 19 — unchanged.
4. **Battery wire cutout**: 7 × 8 through-slot X 63…70, Y −55.125…−47.125, Z −12.3…−4.3
   connecting bay → well void under the grid plate (clears the (60, −50) grid pilot).

## Corrections round 5 (2026-12-17, user review of rev-4 build 5)

1. **Display opening in the BOTTOM lid panel** (BottomPanelL — user-facing once the lid is
   opened): pocket footprint cut through it + 8×8 corner tab for the rear-right screw.
   TopPanel is solid again.
2. **Base cable channel exits the TOP between the hinges** (rear port removed): cut
   X −7…7, Y 47.9…62, Z −12.3…11 — opens through the top face between the arms
   (merges with the pivot scoop), never breaks the rear face.
3. **Lid cable notch opens bottom AND front**: cut X −7…7, Y 44…62, Z 12.5…15.5 in the
   tongue underside — opens downward (onto the base channel when closed) and forward into
   the lower seat void (faces the base cable when the lid is open).

## Corrections round 6 (2026-12-17, user review of rev-4 build 6)

1. **2 mm wall** between the base cable outlet and the keyboard opening: top slot now
   Y 50.125…62 (well edge 48.125 + 2); cable reaches it through a low tunnel
   Y 47.9…50.125, Z −12.3…0 from the well void (below the top surface).
2. **Lid cable notch**: deepened to Z 12.5…20.5 (8 mm — reachable from the display back)
   and extended through the rear face (Y 44…65.625) so it opens bottom, front **and back**.
   LidFrame bottom chamfer re-picked after the notch split the rear edge.

## Corrections round 7 (2026-12-17, user review of rev-4 build 7)

1. **0.5 mm seam gap** (was 1.5): lid slab Z **11.5…28** (was 12.5…29); pivot Z **19.75**;
   barrel top 28 = lid top plane; lid seats/panels/bosses/notch/ports all shifted −1.5.
2. **Keycaps flush with base top (Z 11)**: grid plate raised to Z **1…4** (assumes ~7 mm
   cap above plate top); plate-locating channels' ceiling raised to Z 4; grid pilots now
   Z 4…11. Plate still screwed from below into the frame above.

## Corrections round 8 (2026-12-17, user review of rev-4 build 8)

1. **Floor pad under the keys**: well floor raised Z −12.3…−6.3 (pad 267.7 × 96.25 × 6
   joined into the well). Rev-e numbers: pins reach 8.3 mm below plate top → tips at
   Z −4.3; pad leaves **2 mm** soldering clearance (user: only 2 mm needed, not 4).
   Cavity below the plate: 7.3 mm. Battery-wire cutout and cable tunnel re-cut through
   the pad edge. Grid screws at (±60, ±50) sit outside the pad — drivers still reach.
2. **Grid-plate screws M3×8** (was ×10): head under the plate (Z 1), through the plate,
   5 mm into the pilots → tip Z 9, **2 mm below the base top** — no more holes poking
   through the base top.

(Rounds 6 and 7 already documented above.)

## Corrections round 9 (2026-12-17, user review of rev-4 build 9)

1. **No floating pad**: the key floor is the original slab — well cut now stops at
   Z −6.3 (floor −12.3…−6.3 stays); the separate pad body is gone.
2. **Grid pilots end below the top**: Z 4…10 (depth 6) → 1 mm wall to the base top;
   M3×8 tip Z 9 stays inside. No holes in the base top.
3. **Rear bottom-panel screws to the back**: (±135.35, **55.625**) — counterbore edge
   58.875, 0.55 inside the panel edge (59.425); pilots land in solid floor behind the
   well, not in the thin well-corner strip.

## Corrections round 10 (2026-12-17, user review of rev-4 build 10)

**Key floor removed entirely** (supersedes rounds 8-9 floor): the well is open
top-to-bottom (Z −12.3…11) — see-through with plates removed. Pin tips at Z −4.3 leave
8 mm to the bottom-panel top (≥ the 2 mm soldering clearance, nothing in the way).
Frame 251.6 cm³, interference 0.

## Display retention + lid thickening (2026-12-18)

Structure diagram is correct (`vendor/JC1060F570C_I_W_Y.pdf`): overall stack **20.38**
(16.38 body + connectors), module holes 4× Ø2.00 **threaded** — screws go straight into the
module, no heat-set inserts.

- **Lid thickened +7.5:** LidFrame slab Z 11.5…**35.5** (was …28); TopPanel seat + body
  **32.5…35.5**; wire channel, top panel-clamp bosses/pilots and arm-zone trims all follow
  (+7.5). Pocket ceiling = TopPanel underside **32.5** → stack top 11.5+20.38 = 31.88,
  **0.62 clearance**. Hinge tongue follows the slab (top 35.5, 7.5 above the base-arm
  barrel top 28 — cosmetic step); pivot Y 56.375 / Z 19.75 unchanged. Sweep to 96.75°
  hand-checked: tongue corners land in the well void / open air; verify physically at first
  open.
- **Hole positions** (diagram, Bottom view): (±83.00, ±49.50) from module centre → lid
  coords **(−37.80 / 128.20, −61.00 / 38.00)** (pocket centre X 45.20, Y −11.50).
- **Rule (2026-12-19): no attachment on the flat panels — every attachment lives on the
  TPU frame.** (Panel screws pass through their panels into frame bosses — that stays;
  nothing is fused to or anchored in a panel.)
- **Mounts:** 4 corner **tabs fused into the pocket walls** of the LidFrame (TPU): box from
  each pocket corner to (hole + 4.5), 0.5 embedded in both walls, **Z 28.13…32.25**
  (0.25 above the module corner top 27.88, 0.25 below the panel underside 32.5). Nothing
  attached to TopPanel.
- **Holes (per corner, from the back/top):** Ø5 × 3 head recess down from the tab top
  (Z 29.25…32.25) + **Ø2.2** clearance through the remaining tab (28.13…29.25). Tabs widened
  to hole ± 4.5 (2.0 wall around the recess). M2 SHCS driven **from above** through the open
  TopPanel, head seats in the recess, threads down into the module's threaded corner holes.
  Retention only (no compression clamp). Start **M2×8**; set on the physical board.
- **TopPanel display opening (2026-12-19):** pocket footprint (182.3 × 114.22) cut through
  TopPanel — the panel covers only the wiring bay next to the display; over the display
  area there is just the TPU frame around the pocket. Screws get direct top access, no panel
  removal. 8 × 8 corner tab (TabTopBR) keeps the rear-right panel screw anchored, its
  Ø3.4/Ø6.5 hole re-cut through the tab (HoleTopBR/CboreTopBR). TopPanel volume
  102 078.14 → **39 719.22**; LidFrame **226 789.80** (widened tabs).
- **BottomPanelL shrunk to the bay (2026-12-19):** X −138.35…−48.45 (bay footprint only),
  volume **32 993.3**. Its old display opening + corner-tab features are dead — deleted.
  Right-edge screws moved onto the partition line: new frame bosses/pilots (Ø8×5, Ø4.1)
  fused at front (−51.45, −73.625) and rear (−51.45, 45.625), panel holes
  Ø3.4 + Ø6.5 counterbores at matching X. Panel screw count stays 4.
- **History warnings cleared:** Box9 (battery wire slot) + Box12 (cable tunnel) deleted —
  both obsolete after the key floor was removed (well open top-to-bottom, nothing to cut).
- Checked: panel bbox/volume, 4 panel holes + 2 new bay pilots at positions, 6 bodies,
  full `inspect.interference` **0**; top view: panel covers the bay only.
- **Display moved (2026-12-19):** pocket centre (45.20, −11.50) → **(40.20, −21.50)**
  (−5 X toward the bay, −10 Y away from the hinge = max travel keeping a 2.5 wall;
  "left" as seen facing the display, top = the edge that rises when the lid opens).
  Pocket X −50.95…131.35, Y −78.61…35.61; front wall 2.515. Bay shrunk with it: cavity
  right edge −53.45, wire channel re-cut through the 2.5 wall (X −53.95…−50.45),
  BottomPanelL right edge −50.95. Display tabs/holes shifted with the pocket → holes at
  **(−42.80 / 123.20, −71.00 / 28.00)**. Bay screws stay at X −51.45 (bosses bridge the
  wall; right counterbores open at the panel edge, as at the left corners). TabTopBR
  unchanged (its hole re-cut after its join). Volumes: LidFrame 234 401.3, BottomPanelL
  32 120.0, TopPanel 41 243.7; interference **0**.
- **Bay screws inset (2026-12-19):** right pair moved X −51.45 → **−54.95** (3.5 from the
  panel edge; Ø6 head fully inside the panel, 0.75 margin to the Ø6.5 counterbore edge).
  Bosses/pilots/holes/counterbores all follow; bosses still fuse at the front strip /
  rear frame / wall corners. Rule: panel screws inset so the whole head stays in the
  panel (head Ø6 assumed). Volumes: LidFrame 234 465.7, panel 32 067.3; interference **0**.
- **Flush around the display + 5 mm front wall (2026-12-19):** pocket Y −76.125…38.095
  (+2.485 back → front wall **5.0**; module centre Y −19.015, holes y −68.515/30.485).
  `FlushDisp` cut: display-side seat floor down to the module top **31.88** (X −50.95…138.35,
  Y −75.625…47.625, Z 31.88…35.5) — display and surrounding frame one flat plane; bay seat
  and outer rim stay 35.5/32.5. Tab tops merge into the basin (recesses stay open, M2 heads
  sit below 31.88). Right-wall pilots (136.35) lose 0.62 depth → 4.38, still ≥ 4.
  LidFrame 235 395.1; interference **0**.

## Open

- Carried open items: display screw length on the physical module (M2×8 start),
  first-open sweep check (tongue now 7.5 above the barrel), screw-head details, USB host
  position.

## Hardware

4× M3×8 (grid plate, from below into frame pilots above the plate — no holes in the
bottom panel), 4× M3×8 SHCS (bottom-panel corners — 2 left at (−136.35, ±), 2 new at
(−54.95, −73.625 / 45.625) into the partition-line bosses), 2× M5×14 thumb screws + 2× M5
heat-set inserts in the lid tongue (hinge), M2 self-tap ×4 (Pico), M2 SHCS ×4 (display
retention — Ø5×3 head recess + Ø2.2 through the frame corner tabs, from above into the
module's threaded holes, see Display retention), M3 inserts per panel screw count.