# USB CDC Serial over SSH — Implementation Plan

> **For Hermes:** Use subagent-driven-development skill to implement this plan task-by-task.

**Goal:** Let a USB CDC-ACM or USB-UART device attached to the deck appear as a raw serial PTY on the selected Linux host, with bidirectional bytes carried over the deck's existing SSH session.

**Architecture:** Use an SSH `exec` channel as a raw byte pipe. The deck runs one shared USB Host instance with HID and CDC drivers; the SSH manager opens a non-PTY channel on the selected host and runs a fixed `socat` command that creates a PTY symlink and relays STDIO to it. USB RX is queued to the SSH task; SSH stdout is queued to the USB TX task. No deck TCP listener, deck SSH server, or second SSH authentication is needed.

**Tech Stack:** ESP-IDF 6.1.1 / `esp32s31`, FreeRTOS, espressif USB Host 1.6.1, `espressif/usb_host_cdc_acm` + VCP drivers, david-cermak/libssh 0.12.2, Linux `socat` on the remote host.

---

## Current context and scope

- `docs/design.md:83-87` currently records a **cdc2net-style raw TCP bridge on :2329**, not an SSH channel. This plan replaces that transport for the MVP with SSH `exec`; generic USB/IP remains out of scope.
- The deck is currently an SSH **client** (`firmware/main/sshmgr.c`), not an SSH server. Therefore a literal `ssh -L`/`ssh -R` design would require a new deck SSH server plus a deck TCP serial server; do not start with that larger design.
- MVP: one supported USB serial device, one selected host, raw bidirectional bytes only. No RFC2217, DTR/RTS, baud-rate negotiation, multiple simultaneous hosts, or generic USB device passthrough.
- Remote prerequisite: `socat` installed on each host. The remote PTY link is `$HOME/.local/share/cyberdeck/ttyS31`; the remote command creates its parent directory.
- The fixed remote command is:

  ```sh
  mkdir -p "$HOME/.local/share/cyberdeck" && exec socat - PTY,link="$HOME/.local/share/cyberdeck/ttyS31",rawer
  ```

  The SSH channel must **not** request a PTY. The `-` address is socat STDIO; the PTY side is raw. A host application opens that symlink and uses it like a serial device. See the socat manual's STDIO/PTY/`link` description: https://man7.org/linux/man-pages/man1/socat.1.html.

## Data path

```text
USB CDC RX -> usbserial RX queue -> per-host sshmgr command queue
           -> libssh exec-channel write -> remote socat STDIO
           -> remote PTY symlink -> host flash tool / serial app

host PTY write -> remote socat -> SSH channel stdout
           -> sshmgr host task -> usbserial TX queue -> USB CDC TX
```

All libssh calls remain in the existing per-host SSH task. USB callbacks never call libssh directly.

## Tasks

### Task 1: Define the host relay contract and failure behavior

**Objective:** Make the remote side explicit and testable before firmware changes.

**Files:**
- Create: `docs/usb-serial-ssh.md`
- Modify: `docs/design.md:83-87` (replace the TCP-only transport decision with the SSH exec design and retain TCP as a documented alternative)

**Steps:**
1. Document the exact command above, the PTY path, raw-mode requirement, and the fact that the SSH channel has no PTY request.
2. Specify errors: missing `socat`, permission failure, remote exec failure, EOF, and disconnect must produce a visible/logged serial status and close only the serial channel, not terminal tabs.
3. Add a host-side smoke test using a local PTY and a byte pattern in both directions; expected result is byte-for-byte equality, including NUL and 0xff bytes.
4. Update `docs/design.md` so it no longer implies that :2329 is the selected implementation.

**Verification:** Review the command with `socat -h` on a host and run the local PTY smoke test. Expected: both directions pass; missing `socat` fails cleanly.

### Task 2: Add the USB CDC/VCP dependencies and shared USB Host owner

**Objective:** Support CDC-ACM, CH34x, CP210x, and FTDI without installing the USB Host library twice.

**Files:**
- Create: `firmware/main/usbhost.c`
- Create: `firmware/main/usbhost.h`
- Create: `firmware/main/usbserial.c`
- Create: `firmware/main/usbserial.h`
- Modify: `firmware/main/usbkbd.c` (remove its private `usb_host_install()`/event-loop ownership; register HID through `usbhost`)
- Modify: `firmware/main/main.c` (start the shared USB Host owner once)
- Modify: `firmware/main/CMakeLists.txt` (add new sources and component requirements)
- Modify: `firmware/main/idf_component.yml`
- Modify: `firmware/main/Kconfig.projbuild` and `firmware/sdkconfig.defaults` (serial enable/queue knobs)

**Steps:**
1. Add these registry dependencies, using versions verified against the Espressif registry and the upstream CDC example:

   ```yaml
   espressif/usb_host_cdc_acm: "^2.5.0"
   espressif/usb_host_ch34x_vcp: "^2.2.1"
   espressif/usb_host_cp210x_vcp: "^2.2.0"
   espressif/usb_host_ftdi_vcp: "^2.1.1"
   ```

   Sources: https://components.espressif.com/components/espressif/usb_host_cdc_acm and https://github.com/espressif/esp-idf/tree/master/examples/peripherals/usb/host/cdc.
2. Make `usbhost` the sole owner of `usb_host_install()` and `usb_host_lib_handle_events()`. Install/register HID, CDC-ACM, and requested VCP drivers from that owner; do not call `usb_host_install()` from `usbserial`.
3. Refactor `usbkbd` to use the shared owner while preserving its existing boot-keyboard filtering and callbacks.
4. Implement `usbserial` with one opened device handle. Select the VCP opener by VID/PID (FTDI/CH34x/CP210x), otherwise use CDC-ACM. Ignore unsupported devices without breaking HID enumeration.
5. Give USB RX and SSH-to-USB TX separate bounded PSRAM-preferred queues. RX callbacks copy bytes before returning; TX writes use a bounded timeout and surface disconnect/error state.

**Verification:** Build the firmware and inspect the ELF for the new USB/CDC symbols. Expected: successful `esp32s31` build; HID and CDC paths are linked, and only one USB Host installation path exists.

### Task 3: Add a serial exec channel to the existing SSH manager

**Objective:** Reuse each host's authenticated libssh session instead of creating another session.

**Files:**
- Modify: `firmware/main/sshmgr.h`
- Modify: `firmware/main/sshmgr.c`
- Modify: `firmware/main/usbserial.c` (connect its RX/TX queues to the SSH manager)

**Steps:**
1. Add per-host serial state to `host_t`: channel handle, wanted/open generation, and bounded pending-data state. Keep it independent of terminal tab IDs.
2. Add public APIs in `sshmgr.h`:

   ```c
   bool sshm_serial_attach(int host);
   void sshm_serial_detach(int host);
   void sshm_serial_send(int host, const uint8_t *data, int len);
   ```

   `sshm_serial_send` is called by the USB RX path; it only queues a command. Add a USB-side TX entry point called by the SSH host task; it only queues bytes for the USB task.
3. Add command operations for serial open, close, and USB-to-SSH input. On open, perform `ssh_channel_new` + `ssh_channel_open_session` + `ssh_channel_request_exec` with the fixed command from Task 1. Do **not** call `ssh_channel_request_pty_size` or `ssh_channel_request_shell`.
4. In the host task service loop, drain serial stdout with `ssh_channel_read_timeout(..., is_stderr=0, timeout_ms=10)`, drain stderr, and forward stdout bytes to the USB TX queue. Detect EOF/close and report serial closure.
5. On SSH session loss, free the serial channel safely using the existing connected-session rules, retain `serial_wanted`, and reopen it after reconnect. Do not call libssh after disconnect.
6. Preserve terminal behavior: serial flow control/backpressure must not block other channels or the UI. Use bounded queues and an explicit drop/overflow counter rather than an unbounded allocation.

**Verification:** Native sim compiles the real `sshmgr.c` with USB shims. Test open, bidirectional data, remote EOF, and session reconnect. Expected: no libssh calls from USB callbacks; terminal selftest remains green.

### Task 4: Add native end-to-end serial tests

**Objective:** Exercise the SSH/PTY byte path without requiring USB hardware.

**Files:**
- Create: `sim_native/main_serial_sim.c`
- Create: `sim_native/serial_shim.c`
- Create: `sim_native/serial_shim.h`
- Modify: `sim_native/CMakeLists.txt` (add a `cyberdeck_serial_sim` target)

**Steps:**
1. Use the existing local sshd/key setup from `cyberdeck_sim --selftest` and the real `sshmgr.c`.
2. Replace only USB peripherals with a fake byte source/sink. Attach the serial channel to host 0 and run the real remote `socat` command.
3. Test patterns: ASCII, NUL, 0xff, chunks larger than one USB packet, and a slow reader. Verify exact bytes in both directions.
4. Test remote command failure, EOF, SSH reconnect, queue saturation, and detach while terminal tabs remain open.
5. Add the target to `sim_native/CMakeLists.txt`; do not try to compile ESP USB Host drivers into the Linux sim.

**Verification:**

```sh
cd sim_native
cmake -B build
cmake --build build -j
./build/cyberdeck_sim --selftest
./build/cyberdeck_serial_sim --selftest
```

Expected: existing terminal selftest PASS and serial selftest PASS.

### Task 5: Add the minimal host-selection/UI trigger

**Objective:** Let the user choose which discovered host receives the USB serial PTY.

**Files:**
- Modify: `firmware/main/ui.c`
- Modify: `firmware/main/ui.h` only if new public state is needed
- Modify: `UI.md` (new serial panel/host-picker behavior)

**Steps:**
1. Add a small “USB serial” action to the existing host dropdown/overlay. It lists online hosts from `sshm_host_count()`/`sshm_host_copy()` and calls `sshm_serial_attach(selected_host)`.
2. Show serial state: disconnected, connecting, ready with remote PTY path, error, and overflowed queue. Do not route serial bytes into the VT100 terminal renderer.
3. On device disconnect or explicit close, call `sshm_serial_detach`; keep terminal tabs unchanged.
4. Defer multi-host fan-out and multiple USB devices; reject a second attach with a clear status rather than silently sharing one device.

**Verification:** Headless UI render harness shows each serial state; host selection invokes the correct host index. Expected: no regression in existing picker/tab tests.

### Task 6: Build, hardware validation, and documentation

**Objective:** Verify the actual target and record the supported hardware matrix.

**Files:**
- Modify: `README.md` (feature/status and repo layout)
- Modify: `firmware/README.md` (architecture table and threading rules)
- Modify: `docs/usb-serial-ssh.md` (host setup and limitations)
- Modify: `firmware/dependencies.lock` only through the component manager/build, not by hand

**Steps:**
1. Run the target build with the required preview flag:

   ```sh
   cd firmware
   idf.py --preview set-target esp32s31
   idf.py --preview build
   ```

   Expected: exit 0 and final `cyberdeck.bin` size line. Inspect `build/app.elf` with the toolchain `nm` for `cdc_acm_host_*`, VCP opener, `usbhost`, and serial channel symbols.
2. Flash to the board (replace the port as needed):

   ```sh
   idf.py --preview -p /dev/ttyUSB0 flash monitor
   ```

3. On-target tests, marked hardware-dependent:
   - CDC-ACM device: console/flash tool opens `$HOME/.local/share/cyberdeck/ttyS31`; bytes pass both ways.
   - CH34x, CP210x, and FTDI device: same test with the corresponding VCP driver.
   - Unplug/replug: old channel closes, new device can attach, no crash or stale handle.
   - SSH drop/reconnect: serial reopens; terminal tabs recover as before.
   - USB HID keyboard remains functional while CDC is attached.
   - Sustained traffic: queue overflow is bounded and reported; UI/SSH keepalive remains responsive.
4. Update README/firmware README with verified status only after the corresponding test passes.

## Risks and tradeoffs

- **Not literal port forwarding:** this is SSH `exec` forwarding. If the requirement specifically means `ssh -L`/`ssh -R`, the alternative is a deck SSH server + raw TCP serial server (the old :2329 design), with substantially more attack surface and lifecycle work.
- **USB Host singleton:** a second `usb_host_install()` will fail; shared ownership is mandatory. The local USB Host header documents `ESP_ERR_INVALID_STATE` for an already-installed library.
- **Device compatibility:** CDC-ACM requires the class/interface layout and bulk endpoints described by the Espressif driver; unsupported or proprietary devices must be logged and skipped, not crash enumeration.
- **Raw serial semantics:** PTY byte forwarding does not preserve modem control lines or RFC2217 settings. A flash tool may still configure its own PTY/baud settings.
- **Remote dependency:** `socat` and writable home directory are required; fail visibly if absent.
- **Backpressure:** high-rate USB RX can exceed SSH window/queue capacity. Bounded PSRAM queues and explicit overflow reporting are required; never grow memory without limit.
- **Reconnect:** remote PTY symlinks and libssh channel handles have different lifetimes; reopen both cleanly after session loss.

## Sources checked

- Repository design: `docs/design.md:83-87`; SSH architecture: `firmware/main/sshmgr.c`, `firmware/main/sshmgr.h`.
- Espressif CDC-ACM driver readme: https://components-file.espressif.com/components/espressif/usb_host_cdc_acm/2.5.0/readme.md
- Espressif CDC/VCP example and dependency manifest: https://github.com/espressif/esp-idf/tree/master/examples/peripherals/usb/host/cdc and https://raw.githubusercontent.com/espressif/esp-idf/master/examples/peripherals/usb/host/cdc/main/idf_component.yml
- libssh API declarations: `firmware/managed_components/david-cermak__libssh/libssh-mirror/include/libssh/libssh.h:492-505`; forwarding tutorial: https://api.libssh.org/stable/libssh_tutor_forwarding.html
- socat STDIO/PTY/link/raw documentation: https://man7.org/linux/man-pages/man1/socat.1.html

## Open decision

Default recommendation: implement the SSH `exec`/`socat` design above. Only choose the deck-SSH-server + TCP/:2329 alternative if “forwarding” explicitly means OpenSSH local/remote port forwarding rather than SSH-carried serial bytes.
