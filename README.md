# PINGEQUA Scout Cap v1.0 — Official Multi-Protocol ESP32-C5 Firmware

Official release repository for **PINGEQUA Scout Cap v1.0** (`ESP32-C5HF4`, `4 MB` Flash, `384 KB` SRAM, no PSRAM) — dual-band (**2.4 GHz + 5 GHz**) Wi-Fi 6 + LNA GNSS expansion module for **M5Stack Cardputer-ADV** (and compatible hosts).

> **Single Core Architecture & Release Channels**:
> Starting with **`scout-cap-v0.2.0`**, official Scout Cap firmware is built directly from the open-source multi-protocol core **[`pingequalab/esp32-c5-companion`](https://github.com/pingequalab/esp32-c5-companion)** (`cardputer-adv-ext-cap-scoutcap` board overlay, MIT source + CC0 `SPEC.md`), with 1:1 version alignment across releases.
>
> - **Stable (Factory & Web Flasher)**: **`scout-cap-v0.2.0`** ([this repo Releases](https://github.com/pingequalab/scout-cap-firmware/releases/tag/scout-cap-v0.2.0) · [Web Flasher](https://flash.pingequa.com/devices/scout-cap)) — verified for Evil-Cardputer V2, M5PORKCHOP / OnePork `JanusHog`, USB-C Marauder-Lite, non-C5 Bruce `QUIET_HIZ`, and `C5+ v1.0` text protocol.
> - **Beta (`v0.3.0`) & Pre-Release (`v0.4.0-rc`)**: Published in **[`esp32-c5-companion` Releases](https://github.com/pingequalab/esp32-c5-companion/releases)** as `scout-cap-v0.3.0.*` (Stage 3 **Bruce `C5+`** 5 GHz UART companion & dual-band Wardriving + runtime `hwRev=v1.0` alignment) and `scout-cap-v0.4.0-rc.*` (`C5+ v2.0` binary COBS transport, K=3 dual-band scan & 5 GHz spectrum histogram).
> - **Archived Legacy (Evil-Only)**: `scout-cap-v1.0.0` and `scout-cap-v1.1.0` (preserved in [`firmware/scout-cap-c5/`](firmware/scout-cap-c5/) and archived GitHub releases) remain downloadable for reference without breaking old links and are superseded by `v0.2.0+`.

- **Active Open-Source Firmware Core**: [pingequalab/esp32-c5-companion](https://github.com/pingequalab/esp32-c5-companion) (`MIT` code + `CC0 1.0` `docs/SPEC.md`)
- **Hardware Architecture, 14-Pin Rules & Firmware Matrix (Scout Cap v1.0)**: [www.pingequa.com/blogs/guides-tutorials/scout-cap-cardputer-adv-hardware-architecture-specs](https://www.pingequa.com/blogs/guides-tutorials/scout-cap-cardputer-adv-hardware-architecture-specs)
- **Web Flasher (One-Click Browser Update)**: [flash.pingequa.com/devices/scout-cap](https://flash.pingequa.com/devices/scout-cap)
- **Official Stable Releases & SHA-256 Checksums**: [GitHub Releases](https://github.com/pingequalab/scout-cap-firmware/releases)
- **Upstream Beta / Pre-Release Builds (`v0.3.0`, `v0.4.0-rc`)**: [esp32-c5-companion Releases](https://github.com/pingequalab/esp32-c5-companion/releases)
- **Online Wiki & Product Page**: [Wiki](https://www.pingequa.com/pages/wiki#scout-cap) · [Scout Cap v1.0](https://www.pingequa.com/products/cardputer-adv-scout-cap)
- **License**: MIT (see [`LICENSE`](LICENSE))

---

## Release Channels & Version Matrix

| Channel | Version | Distribution | Status & Scope |
|---|---|---|---|
| **Stable (Recommended)** | `scout-cap-v0.2.0` | [scout-cap-firmware Releases](https://github.com/pingequalab/scout-cap-firmware/releases/tag/scout-cap-v0.2.0) · [Web Flasher](https://flash.pingequa.com/devices/scout-cap) | Factory & Web Flasher stable release: Evil-Cardputer V2, M5PORKCHOP / OnePork `JanusHog`, Marauder-Lite, non-C5 Bruce `QUIET_HIZ`, `C5+ v1.0` & Quartermaster v1 text subset |
| **Beta** | `v0.3.0` (`scout-cap-v0.3.0.*`) | [`esp32-c5-companion` `v0.3.0`](https://github.com/pingequalab/esp32-c5-companion/releases/tag/v0.3.0) | Stage 3 **Bruce `C5+` (CC0 1.0)** 5 GHz UART companion & concurrent WiGLE 1.6 Wardriving ([`BruceDevices/firmware#3229`](https://github.com/BruceDevices/firmware/pull/3229)), plus `hwRev=v1.0` alignment |
| **Pre-Release** | `v0.4.0-rc` (`scout-cap-v0.4.0-rc.*`) | [`esp32-c5-companion` `v0.4.0-rc`](https://github.com/pingequalab/esp32-c5-companion/releases/tag/v0.4.0-rc) | `C5+ v2.0` binary COBS framing & baud negotiation, K=3 dual-band scan (`106 ms` passive DFS), 5 GHz spectrum histogram (`MSG_SPEC_HIST`), and four-guard non-DFS research TX |
| **Archived Legacy** | `scout-cap-v1.0.0`, `scout-cap-v1.1.0` | [`firmware/scout-cap-c5/`](firmware/scout-cap-c5/) · [Archived Releases](https://github.com/pingequalab/scout-cap-firmware/releases) | Legacy single-protocol Evil-only builds kept for link compatibility only |

---

## Key Capabilities

One firmware image built from `esp32-c5-companion` gives Scout Cap v1.0 **five zero-collision serial protocols** plus background ESP-NOW wardriving on a static `384 KB` no-PSRAM budget:

1. **Evil-Cardputer V2.0.0 & Legacy Master (`PROTO_EVIL_UART` + `ESPNOW_EVIL_BG`)**: Plug-and-play dual-band 2.4/5 GHz wardriving over the Cardputer-ADV 14-pin header and `PING` / `IDENT` / `INFO` / `SCAN` / `BAND` / `CHAN` / `QUIET` serial control.
2. **M5PORKCHOP / OnePork (`PROTO_JANOS_PORKCHOP` · Verified since `v0.2.0`)**: Native `JanusHog` protocol (`ping`, `pork_caps` with `gps=0` capability flag, non-blocking `scan_networks`, `show_scan_results` with `"Scan still in progress..."` guard, `stop`, `channel_view`) enabling concurrent 5 GHz Auto-Scan alongside Scout Cap's independent `Serial2` GNSS (`G15/G13`).
3. **Non-C5 Firmware Coexistence (`QUIET_HIZ` Bus Protection)**: UART1 TX (`GPIO7 → ADV G6`) boots in high-impedance `INPUT`, enforces a 4-layer ASCII wake gate, and returns to Hi-Z on `QUIET` / `C5+QUIET` or `30 s` idle — bench-verified with non-C5 **Bruce v1.17** (`0` bus contention, `0` reboots).
4. **USB-C Marauder-Lite Recon (`PROTO_MARAUDER_LITE`)**: Receive-only 802.11 Beacon/Probe sniffing over a zero-heap lock-free SPSC ring (`scanall`, `sniffbeacon`, `sniffprobe`, `stopscan`, `list -a`, `channel`, `wardrive`, `clearlist`).
5. **Bruce `C5+` (CC0 1.0, `PROTO_C5P`)**: `C5+ v1.0` text protocol (`C5+HELLO` / `C5+SCAN` / `C5+STOP` / `C5+QUIET`) is built into `scout-cap-v0.2.0`, bench-verified end-to-end for Bruce 5 GHz companion & concurrent dual-band Wardriving in [`esp32-c5-companion v0.3.0`](https://github.com/pingequalab/esp32-c5-companion/releases/tag/v0.3.0) (upstream PR [`BruceDevices/firmware#3229`](https://github.com/BruceDevices/firmware/pull/3229)), and extended with `C5+ v2.0` binary COBS / K=3 scanning / spectrum telemetry in [`v0.4.0-rc`](https://github.com/pingequalab/esp32-c5-companion/releases/tag/v0.4.0-rc).
6. **Quartermaster v1 (`PROTO_QM`, Wired Text Subset)**: Clean-room text protocol adapter (`#HELLO`/`@H`/`@W`) included for wired text hosts (hub/pairing commands and CardputerZero custom GPIO FLOW framing are outside the current companion adapter).
7. **Reliability & Power Upgrades**: Non-blocking async dual-band scanner (millisecond command/interrupt response), passive-only DFS (`52–144`) / `12–14` / `169–177` regulatory mask, `150 ms` rail-stabilized RF startup + one-shot `phy` NVS self-heal, and `5 s` Radio-Off idle power saving without dropping native USB-CDC.

---

## Hardware Reference (Scout Cap v1.0)

| Parameter | Specification |
|---|---|
| SoC | `ESP32-C5HF4` (dual-band 2.4 GHz / 5 GHz Wi-Fi 6, 48 MHz XTAL) |
| Flash / PSRAM | **4 MB** SPI Flash (`DIO`, `80 MHz`, `huge_app` 3 MB `app0`), no PSRAM |
| USB Interface | Native USB-Serial/JTAG (`303A:1001`, `CDCOnBoot=cdc`) |
| Boot Button | Top-side pinhole `BOOT` (`GPIO28`); no dedicated physical `RESET` button |
| Host UART1 Link | `ADV G5 -> C5 GPIO6 (RX)`, `C5 GPIO7 (TX, QUIET_HIZ) -> ADV G6` (`115200 8N1` default; `C5+ v2.0` negotiates higher baud and auto-reverts to `115200` + `QUIET_HIZ`) |
| Host Reset Line | `ADV G4 -> Q_RST` (open-drain N-MOS, active-HIGH resets C5) |
| GNSS Bus | Dedicated LNA GNSS on `EXT #12/#14` (`ADV G13/G15`, `115200 8N1` NMEA) |
| Status LED | None (`GPIO27` strapping pin is never initialized or driven) |

> **Dual-Power Protection Note**: Scout Cap v1.0 includes hardware reverse-current protection (`D_VBUS` Schottky diode on USB-C VBUS + `1 kΩ` series resistors on all four EXT UART lines), paired with Cardputer-ADV host-side reverse-current protection (`SS34`). Simultaneous 14-pin header and USB-C connection is hardware-protected and bench-verified for firmware updates, serial telemetry, and concurrent top-header GNSS + USB-C C5 operation. Switch the host OFF before seating or removing the 14-pin header.

---

## Flashing Official Stable Release (`scout-cap-v0.2.0`)

### Option 1: Browser Web Flasher (Recommended)

Open **[flash.pingequa.com/devices/scout-cap](https://flash.pingequa.com/devices/scout-cap)** in Chrome or Edge (Web Serial). The flasher verifies SHA-256 checksums and writes all four segments (`0x2000`, `0x8000`, `0xe000`, `0x10000`), automatically migrating from legacy `v1.x` default partitions to `huge_app` (`3 MB` `app0`).

### Option 2: `esptool` CLI

1. Download the release assets from [GitHub Releases](https://github.com/pingequalab/scout-cap-firmware/releases/tag/scout-cap-v0.2.0) (or `scout-cap-v0.3.0.merged.bin` / `scout-cap-v0.4.0-rc.merged.bin` from [`esp32-c5-companion` Releases](https://github.com/pingequalab/esp32-c5-companion/releases) for Beta / Pre-Release testing) and verify with `shasum -a 256 -c SHA256SUMS.txt`.
2. Flash the full 4 MB merged image (recommended for clean installs or recovery):
   ```bash
   # esptool >= 5.0 (for esptool.py v4.x, replace write-flash with write_flash)
   esptool --chip esp32c5 --port <PORT> --baud 921600 \
     --before default-reset --after watchdog-reset \
     write-flash --flash-mode dio --flash-freq 80m --flash-size 4MB \
     0x0 scout-cap-v0.2.0.merged.bin
   ```

Individual segment map for `scout-cap-v0.2.0` (identical offsets to legacy releases):

| File | Flash Offset | Role |
|---|---|---|
| `scout-cap-v0.2.0.bootloader.bin` | `0x2000` | ESP32-C5 Bootloader (`DIO`, `80 MHz`, `4 MB`) |
| `scout-cap-v0.2.0.partitions.bin` | `0x8000` | `huge_app` 4 MB partition table (`nvs @0x9000`, `otadata @0xe000`, `app0 @0x10000` 3 MB) |
| `boot_app0.bin` | `0xe000` | OTA data initial image |
| `scout-cap-v0.2.0.app.bin` | `0x10000` | Application binary (`PINGEQUA-scout-cap 0.2.0`) |
| `scout-cap-v0.2.0.merged.bin` | `0x0` | Full 4 MB factory/recovery image |

> **Post-Flash Reboot Note (`ESP32-C5` Native USB)**: After Web Serial flashing or if `hard-reset` lands in `boot:0x28` download mode, unplug and replug the USB-C cable (or use `--after watchdog-reset` in `esptool`) for a clean cold boot.

---

## Verifying Over USB-CDC Serial (`115200 8N1`)

Send any protocol command terminated with `\n`:

```text
PING        -> PONG scoutCapFw=0.2.0                                         # reports active fw version (0.3.0 / 0.4.0-rc on newer builds)
IDENT       -> PINGEQUA|brand=PINGEQUA|device=scout-cap|...|fw=0.2.0|...     # v0.3.0+ aligns hwRev=v1.0
pork_caps   -> pork_caps|proto=1|file_get=0|gps=0|fw=c5-companion
C5+HELLO    -> @OK	C5P	1.0	ESP32-C5	2G,5G
```

---

## Repository Layout

- **`README.md`**: Official Scout Cap v1.0 firmware documentation, release channels, hardware reference, and flashing guide.
- **[`firmware/scout-cap-c5/`](firmware/scout-cap-c5/)**: Archived legacy single-protocol Evil-only source (`scout-cap-v1.0.0` / `scout-cap-v1.1.0`), kept unmodified for historical release reproducibility. Active multi-protocol firmware source (`v0.2.0` and later) lives in **[`pingequalab/esp32-c5-companion`](https://github.com/pingequalab/esp32-c5-companion)**.

---

## RF Compliance Boundary

`scout-cap-v0.2.0` (and `v0.3.0` Beta) refuses offensive/jamming commands (`deauth`, `attack`, `beaconspam`, `DEAUTH ON`), keeps promiscuous sniffing strictly receive-only (`0 TX`), and enforces passive scanning on DFS (`52–144`), `12–14`, and `169–177`. In upstream `esp32-c5-companion` `v0.4.0-rc+`, optional controlled non-DFS laboratory frame transmission under `C5+ v2.0` is gated by `C5C_ENABLE_RESEARCH_TX` and four non-bypassable guards (DFS lockout, `3 s` challenge-response lease, `<= 20 fps` rate limit, and dead-man switch — see [`esp32-c5-companion`](https://github.com/pingequalab/esp32-c5-companion#licensing--rf-compliance-boundary)). Firmware alone carries no standalone FCC ID, CE, or SRRC hardware certification; end-product RF compliance and regulatory certification remain the responsibility of the hardware integrator and end user.
