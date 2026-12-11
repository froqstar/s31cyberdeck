# sim/ — LEGACY

Interactive UI **mock** for the S31 cyberdeck (SDL window, `tiny_ttf` runtime fonts,
hardcoded hosts, fake tmux sessions, no SSH/WireGuard). This was the original design
prototype the layout was iterated on.

**Superseded — do not extend this.** The live UI is:

- `../firmware/main/ui.c` — the real firmware UI (ported from this mock: embedded
  bitmap fonts instead of tiny_ttf, real `term_t`, sshmgr events, net.c WiFi).
- `../sim_native/` — headless harness that compiles the **real** `ui.c` against
  stubbed peripherals and renders UI states to PPM/PNG.

Kept here for design reference and the historical `shots*/` screenshots only.