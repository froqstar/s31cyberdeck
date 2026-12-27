# Core dump over UART — extraction recipe

For panics with `CONFIG_ESP_COREDUMP_ENABLE_TO_UART` (deck default): the panic
handler prints the whole core dump as base64 between
`================= CORE DUMP START =================` and
`... CORE DUMP END ...` on the serial console.

## Extract

1. Capture serial while the deck reboots (pyserial, RTS pulse for EN reset;
   esptool `run` leaves the chip in download mode and races the capture).
2. Slice the log from the first START to the first END marker, keep only
   base64 lines, concatenate, decode.
3. The blob is `core_dump_header_t` (12 bytes: `data_len u32`, `version u32`,
   `chip_rev u32`) followed by a 58 KB-class ELF image. **Truncate the blob to
   `12 + data_len`** — the checksum line after the dump otherwise rides along.
4. Analyse with the standalone tool:

   ```bash
   pip install esp-coredump
   esp-coredump info_corefile firmware/build/cyberdeck.elf \
       -c /tmp/opencode/core.dump -t raw
   ```

## Gotchas (all hit for real, 2026-12)

- **UART drops chunks.** At 115200 with the system still logging, whole
  48-byte base64 chunks vanish mid-stream (~0.4 % of a 58 KB dump). The SHA256
  check then fails with a trailing-zeros "should be" value. Bypass:
  `COREDUMP_IGNORE_SHA=1` env (patch in
  `~/.local/lib/python3.13/site-packages/esp_coredump/corefile/loader.py`,
  `_sha256_validate`). A dropped chunk zeroes a few bytes of one segment; the
  backtrace usually still resolves.
- The panic header (`Guru Meditation Error` + register dump + 1 KB stack
  window) is printed **before** the dump and is often enough on its own:
  symbolize MEPC/RA with `riscv32-esp-elf-addr2line -f -C -e build/cyberdeck.elf <addr>`.
- Address ranges on this target: flash text `0x50000020–0x501c7100`,
  IRAM0 `0x2f000000–0x2f019280`, ROM/INTC `0x2f800000+`, PSRAM `0x50700000+`.
  `0x2f80065a`-style RAs are ROM vector-table addresses — stale, ignore them.
- The dump ELF's phdr table can look scrambled when chunks dropped; don't
  hand-parse it — feed the whole blob to esp-coredump.

## Case that started this (2026-12-27)

SSH to a tailnet peer negotiating `mlkem768x25519-sha256`: deck generates an
ML-KEM-768 keypair; libcrux keygen (deep chain of 1–2 KB frames,
`ind_cca_generate_keypair` → poly matrix/NTT) overflowed the `ssh` task's
32 KB PSRAM stack. Fix: `TASK_STACK` 65536 in `sshmgr.c`.