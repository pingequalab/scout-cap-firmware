# PINGEQUA Scout Cap v1.0 — Official Multi-Protocol ESP32-C5 Firmware

Official release repository for **PINGEQUA Scout Cap v1.0** (`ESP32-C5HF4`, `4 MB` Flash, `384 KB` SRAM, no PSRAM) — dual-band (**2.4 GHz + 5 GHz**) Wi-Fi 6 + passive BLE 5 + LNA GNSS expansion cap for **M5Stack Cardputer-ADV**, **CardputerZero**, and standalone USB-C operation.

> **Single Core Architecture & Release Channels**:
> Official Scout Cap firmware is built directly from the open-source multi-protocol core **[`pingequalab/esp32-c5-companion`](https://github.com/pingequalab/esp32-c5-companion)** (`cardputer-adv-ext-cap-scoutcap` board overlay, MIT code + CC0 `SPEC.md`), with 1:1 version alignment across releases.
>
> - **Stable (Factory & Web Flasher)**: **`scout-cap-v0.4.1`** ([this repo Releases](https://github.com/pingequalab/scout-cap-firmware/releases/tag/scout-cap-v0.4.1) · [Upstream `v0.4.1`](https://github.com/pingequalab/esp32-c5-companion/releases/tag/v0.4.1) · [Web Flasher](https://flash.pingequa.com/devices/scout-cap)) — unifies **Quartermaster v1** (`board=scout-c5`, `@I` factory MAC identity, `#LED,none` lock, `obsclock1` `#CLOCK/@T/@O` timing, 45-country `#CHANMASK` discovery, 2048 Wi-Fi + 512 BLE dedup, on-demand passive NimBLE `@B`), **Native Direct-Node ESP-NOW Hub** (`#HUB/#PAIR/#ADMIT/#FORGET/#TO/#USB` for up to 17 wireless Quartermaster leaves with empty-poll sequence isolation), wire-free CardputerZero top-port **`SYNC-2W v4`** hardware half-duplex (`GPSPI2 Mode 1 + Level-3 IRAM PCNT`, `58.79 KB/s` half-duplex / `72.34 KB/s` unidirectional at `4.91%` CPU over a 2-hour endurance soak), **Bruce `C5+` v1.0/v2.0 (CC0 1.0)** & non-C5 Bruce `QUIET_HIZ`, **Evil-Cardputer V2.0.0**, **M5PORKCHOP / OnePork `JanusHog`**, and **USB-C Marauder-Lite**.
> - **Previous Stable**: **`scout-cap-v0.2.0`** ([Releases](https://github.com/pingequalab/scout-cap-firmware/releases/tag/scout-cap-v0.2.0)) — remains selectable in the Web Flasher for rollback.
> - **Archived Legacy (Evil-Only)**: `scout-cap-v1.0.0` and `scout-cap-v1.1.0` (preserved in [`firmware/scout-cap-c5/`](firmware/scout-cap-c5/) and archived GitHub releases) remain downloadable for reference without breaking old links and are superseded by `v0.4.1`.

- **Active Open-Source Firmware Core**: [pingequalab/esp32-c5-companion](https://github.com/pingequalab/esp32-c5-companion) (`MIT` code + `CC0 1.0` `docs/SPEC.md`)
- **Official Hardware Wiki & Pinout Reference**: [wiki.pingequa.com/scout-cap](https://wiki.pingequa.com/scout-cap)
- **Hardware Architecture, 14-Pin Rules & Firmware Matrix (Scout Cap v1.0)**: [www.pingequa.com/blogs/guides-tutorials/scout-cap-cardputer-adv-hardware-architecture-specs](https://www.pingequa.com/blogs/guides-tutorials/scout-cap-cardputer-adv-hardware-architecture-specs)
- **Web Flasher (One-Click Browser Update)**: [flash.pingequa.com/devices/scout-cap](https://flash.pingequa.com/devices/scout-cap)
- **Official Stable Releases & SHA-256 Checksums**: [GitHub Releases](https://github.com/pingequalab/scout-cap-firmware/releases)
- **Upstream Multi-Board Releases (All 6 ESP32-C5 Targets)**: [esp32-c5-companion Releases](https://github.com/pingequalab/esp32-c5-companion/releases/tag/v0.4.1)
- **Product Page**: [Scout Cap v1.0](https://www.pingequa.com/products/cardputer-adv-scout-cap)
- **License**: MIT (see [`LICENSE`](LICENSE))

## CardputerZero integration reference

The [Quartermaster GPIO engineering note](docs/cardputerzero-quartermaster.md) documents a separate CardputerZero adaptation: independent C5 and GPS routes, the bounded FLOW transport, host ownership, detached USB flashing, recovery and the physical checks completed so far. Its [acceptance reference](docs/cardputerzero-quartermaster.json) records exact versions and remaining limits. The tested FLOW image is separate from PINGEQUA's official multiprotocol releases (`scout-cap-v0.4.1`, which independently ships Quartermaster v1 + `obsclock1` + `#CHANMASK` + Direct Hub + wire-free `SYNC-2W v4`); this note does not claim those images are interchangeable or that wireless hub operation is fully accepted under the FLOW image.

---

## Release Channels & Version Matrix

| Channel | Version | Distribution | Status & Scope |
|---|---|---|---|
| **Stable (Recommended)** | `scout-cap-v0.4.1` | [scout-cap-firmware Releases](https://github.com/pingequalab/scout-cap-firmware/releases/tag/scout-cap-v0.4.1) · [Web Flasher](https://flash.pingequa.com/devices/scout-cap) | Factory & Web Flasher release aligned 1:1 with `esp32-c5-companion v0.4.1 @ b529da7`: Quartermaster v1 (`board=scout-c5`, `@I`, `#LED,none`, `obsclock1` `#CLOCK/@T/@O`, 45-country `#CHANMASK`, 2048 Wi-Fi / 512 BLE dedup), Native Direct-Node ESP-NOW Hub (`17` leaves + empty-poll sequence isolation), On-Demand Passive NimBLE `@B`, wire-free CardputerZero **`SYNC-2W v4`** hardware half-duplex (`2h` soak verified), Bruce `C5+` v1.0/v2.0 (CC0 1.0) & non-C5 `QUIET_HIZ`, Evil-Cardputer V2.0.0, M5PORKCHOP `JanusHog`, and USB-C Marauder-Lite |
| **Previous Stable** | `scout-cap-v0.2.0` | [scout-cap-firmware Releases](https://github.com/pingequalab/scout-cap-firmware/releases/tag/scout-cap-v0.2.0) | Earlier Stage 2 release retained for rollback |
| **Archived Legacy** | `scout-cap-v1.0.0`, `scout-cap-v1.1.0` | [`firmware/scout-cap-c5/`](firmware/scout-cap-c5/) · [Archived Releases](https://github.com/pingequalab/scout-cap-firmware/releases) | Legacy single-protocol Evil-only builds kept for link compatibility only |

---

## Host Ecosystem Status (Official vs. PINGEQUA Preview) & Launch-Stage Roadmap

**Scout Cap v1.0 is an actively expanding new-release platform.** The factory 5-in-1 companion firmware (`v0.4.1`) and dual-host hardware (`Cardputer-ADV` & `CardputerZero`) are production-verified, while deep host-side adaptations across open-source ecosystems continue to land upstream. Existing Scout Cap v1.0 units upgrade in the browser at [flash.pingequa.com/devices/scout-cap](https://flash.pingequa.com/devices/scout-cap) with zero hardware changes.

| Host & Firmware Ecosystem | Status | Recommended Host Build | Practical Setup Reality |
|---|---|---|---|
| **CardputerZero · Quartermaster** | **Official Ready** | **Official Upstream** | Upstream [PR #47](https://github.com/valleytechsolutions/Quartermaster/pull/47) is merged. Works out of the box with `scout-cap-v0.4.1` for wire-free `SYNC-2W v4` cold-boot auto-join, `921600` USB-C, 17-node Direct Hub, and on-demand BLE 5. |
| **Cardputer-ADV · M5PORKCHOP / OnePork** | **Official Ready** | **Official Upstream** | Upstream [PR #65](https://github.com/0ct0sec/M5PORKCHOP/pull/65) is merged. `JanusHog` 5 GHz runs concurrently with onboard `AT6668` GNSS via `pork_caps (gps=0)`. |
| **Cardputer-ADV · Evil-M5Project** | **PINGEQUA Preview Ready** | **PINGEQUA Preview** (Recommended) or Official `v2.0.0` | **PINGEQUA Preview** ([`evil-v2-preview-20261225`](https://github.com/pingequalab/Evil-M5Project/releases/tag/evil-v2-preview-20261225), MIT, live on [flash.pingequa.com/devices/cardputer-bruce](https://flash.pingequa.com/devices/cardputer-bruce), bundling open [PR #176](https://github.com/7h30th3r0n3/Evil-M5Project/pull/176)) enables zero-config `RX6/TX5` auto-discovery, AT6668 GNSS NMEA rejection, wake-from-`STOP`, and clean `QUIET` teardown (with one-click switch back to Official). On unmodified **Official `v2.0.0` (`c0d36a6`)**, `Wardriving Master` (ESP-NOW) works out of the box, while wired `ESP32C5 Serial` requires manual `c5_rx=6` / `c5_tx=5` (`c5_rst=-1`) in `/evil/config/config.txt`. Note: on companion `v0.4.1`, use `Wardriving Master` (ESP-NOW) for 5 GHz logging. |
| **CardputerZero · RaspyJack (`RJAK`)** | **Upstream PR Open** | **Community Preview Channel** (when published) | Five MIT PRs ([#157](https://github.com/7h30th3r0n3/Raspyjack/pull/157)–[#161](https://github.com/7h30th3r0n3/Raspyjack/pull/161)) are open upstream for cable-free `SYNC-2W v4` bridging and `C5+` dual-band recon. Preview `arm64.deb` builds and the one-command `--revert-official` channel switcher publish via [pingequalab/Raspyjack/releases](https://github.com/pingequalab/Raspyjack/releases). |
| **Cardputer-ADV · Bruce Firmware** | **Upstream PR Open** | **Official `v1.17` (Safe Coexist)** | Official `v1.17` coexists cleanly with zero UART contention via `QUIET_HIZ`. Native `C5+` 5 GHz companion support ([PR #3229](https://github.com/BruceDevices/firmware/pull/3229)) is under upstream review. |
| **Standalone USB-C · Marauder-Lite** | **Official Ready** | **Pre-Flashed (`v0.4.1`)** | Built-in strictly receive-only (`0 TX`) dual-band recon and serial diagnostics over `303A:1001`. |

### Concise Adaptation Plan (Upstream-First)

- **Merge Open Host PRs**: Drive `Evil-M5Project#176`, `Raspyjack#157–#161`, and `Bruce#3229` into upstream mainlines; each PINGEQUA Preview channel retires automatically back to the official binary once upstream merges and releases.
- **Companion Wired `WARD|` Mirror**: Add optional wired UART `WARD|...|bssid=...` mirroring to a future `esp32-c5-companion` release so Evil single-radio `Wardriving` and `WiFi Scan` (`c5_uart_ward`) can ingest 5 GHz APs over UART in addition to ESP-NOW `Wardriving Master`.
- **CardputerZero `SYNC-2W v4` & Channel Hygiene**: Continue hardening host bus guards and RaspyJack preview channel switching (`apt-mark hold` + `--revert-official`) alongside Hydra RF.
- **Ongoing Multi-Ecosystem Polish**: Expand zero-config workflows and host diagnostics across M5PORKCHOP and community projects with zero hardware swap required on existing Scout Cap v1.0 units.

---

## Key Capabilities (`scout-cap-v0.4.1`)

One firmware image built from `esp32-c5-companion v0.4.1` gives Scout Cap v1.0 **five zero-collision serial protocols**, **native ESP-NOW hub relay**, **on-demand passive BLE 5**, and **wire-free CardputerZero hardware half-duplex transport** on a static `384 KB` no-PSRAM budget:

1. **Quartermaster v1 + Native Direct-Node ESP-NOW Hub (`PROTO_QM`)**:
   - Full wired scanner (`board=scout-c5`, unconditional `@I` 6-byte factory MAC identity, `#LED,none` safety lock, `obsclock1` `#CLOCK/@T/@O` conservative observation timing, 45-country `#CHANMASK,<CC>` regulatory policy discovery, and 2048 Wi-Fi + 512 BLE deduplication in a shared `32 KB` pool).
   - **On-Demand Passive NimBLE `@B` Observer**: `0` Bluetooth RAM tax when idle or `ble=0`, `16 KiB` largest-block / `64 KiB` total-heap pre-admission floor (`12 KiB / 24 KiB` runtime guard), and synchronous `loopTask` teardown (verified `44/44 PASS` over USB `921600`, `76,202 → 35,064 → 75,904 B`).
   - **Native Direct-Node ESP-NOW Hub** (`#HUB`, `#PAIR`, `#ADMIT`, `#FORGET`, `#TO`, `#USB`; integrating all 7 ValleyTech / Kal PR #1 commits `315d894..9921558b`): encrypted P-256 ECDH + ESP-NOW relay for up to 17 native Quartermaster wireless leaves (`+espnow+hub`, `+coord1` while active, `+obsclock1`, plus empty-poll sequence isolation; bench-verified `15/15 PASS`, `257` relayed frames with official `quartermaster-node-1.3.1-esp32c5.bin`).
   - **Wire-Free CardputerZero Top-Port `SYNC-2W v4`** (`BCM7` / `BCM22`, zero USB cable, audio intact, no kernel lock): boots in `115200 8N1 UART1 + QUIET_HIZ`, upgrades on `#SYNC2W,1*7F` to clock-synchronous 4-phase hardware half-duplex (`GPSPI2 Mode 1 + Level-3 IRAM PCNT` with `505`-clock `63 B` CRC-16 uplink, `16`-clock `2 B` CRC-7 token, `17`-clock `2 B` `DL_GRANT` online backpressure, `504`-clock `63 B` downlink, `250 ms` intra-frame self-healing, and `0` `.flash.text`/`.flash.rodata` ISR violations across all 6 ELF call graphs). Verified on CardputerZero (`Linux 6.18.39+rpt-rpi-v8` standard non-RT `SCHED_OTHER` with concurrent `/dev/serial0` GNSS) over a **2-hour (`7,200 s`) endurance soak**: **`58.79 KB/s`** half-duplex / **`72.34 KB/s`** unidirectional at **`4.91%` CPU** (C `1.25 MHz` backend; `48,369` data frames + `398,120` polls, `2.44 MB` RX, `handshakes=1, crc_retry=0, dl_rst=0, pty_drop=0, cs_err=0, rst=0`, zero heap drift across 8 × `15-min` `#STOP/#START` NimBLE cycles `min=40,144 B / med=42,660 B`, `1,436/1,436` `#CLOCK/@T` RTT `med=5.87 ms / max=21.29 ms`, `115,537` GNSS NMEA `0` errors) and **`23.91 KB/s`** half-duplex / **`28.51 KB/s`** unidirectional (`23/23 PASS`, `crc_retry=0, drop=0`, pure-Python `mmap` backend).
2. **Bruce `C5+` (CC0 1.0, `PROTO_C5P`) & Non-C5 Bruce `QUIET_HIZ` Coexistence**:
   - Supports `C5+ v1.0` text (`C5+HELLO` / `C5+SCAN` / `C5+STOP` / `C5+QUIET`) and `C5+ v2.0` binary COBS transport, baud negotiation, K=3 dual-band scan (`106 ms` passive DFS), and 5 GHz spectrum histogram telemetry (`MSG_SPEC_HIST`).
   - UART1 TX (`GPIO7 -> ADV G6`) boots in high-impedance `QUIET_HIZ` `INPUT` behind a 4-layer ASCII wake gate and returns to Hi-Z on `QUIET` / `C5+QUIET` or `30 s` idle — bench-verified with non-C5 **Bruce v1.17** (`0` bus contention, `0` reboots).
3. **Evil-Cardputer V2.0.0 & Legacy Master (`PROTO_EVIL_UART` + `ESPNOW_EVIL_BG`)**:
   - Works out of the box with `Wardriving Master` via ESP-NOW on both Official `v2.0.0` and `2.0.0-dev · PINGEQUA Preview` (`evil-v2-preview-20261225`, which adds zero-config `RX6/TX5` UART auto-discovery and GNSS NMEA filtering from open `PR #176`), or standalone over USB-C as a wireless 5 GHz node alongside Hydra RF / RF Pack / Stick RF hosts. Supports `PING` / `IDENT` / `INFO` / `SCAN` / `BAND` / `CHAN` / `QUIET`.
4. **M5PORKCHOP / OnePork (`PROTO_JANOS_PORKCHOP`)**:
   - Native `JanusHog` protocol (`ping`, `pork_caps` with `gps=0` capability flag, non-blocking `scan_networks`, `show_scan_results`, `stop`, `channel_view`) enabling concurrent 5 GHz Auto-Scan alongside Scout Cap's dedicated `Serial2` AT6668 GNSS (`G13/G15`).
5. **USB-C Marauder-Lite Recon (`PROTO_MARAUDER_LITE`)**:
   - Strictly receive-only (`0 TX`) 802.11 Beacon/Probe sniffing over a zero-heap lock-free SPSC ring (`scanall`, `sniffbeacon`, `sniffprobe`, `stopscan`, `list -a`, `channel`, `wardrive`, `clearlist`).
6. **Reliability & Power Safeguards**:
   - Non-blocking async dual-band scanner, passive-only DFS (`52–144`) / `12–14` / `169–177` regulatory mask, `150 ms` rail-stabilized RF startup + one-shot `phy` NVS self-heal, and `5 s` Radio-Off idle power saving without dropping native USB-CDC.

---

## Hardware Reference (Scout Cap v1.0)

| Parameter | Specification |
|---|---|
| SoC | `ESP32-C5HF4` (dual-band 2.4 GHz / 5 GHz Wi-Fi 6 + BLE 5, 48 MHz XTAL) |
| Flash / PSRAM | **4 MB** SPI Flash (`DIO`, `80 MHz`, `huge_app` 3 MB `app0`), no PSRAM |
| Supported Hosts | **M5Stack Cardputer-ADV** (14-pin EXT) · **CardputerZero** (14-pin EXT `SYNC-2W v4` or USB-C `921600`) · **Standalone USB-C** |
| USB Interface | Native USB-Serial/JTAG (`303A:1001`, `CDCOnBoot=cdc`) |
| Boot Button | Top-side pinhole `BOOT` (`GPIO28`); no dedicated physical `RESET` button |
| Host UART1 / `SYNC-2W` Link | `ADV G5 / Pi BCM7 -> C5 GPIO6 (RX)`, `C5 GPIO7 (TX, QUIET_HIZ / GPSPI2 MISO) -> ADV G6 / Pi BCM22` (`115200 8N1` boot default; upgrades on demand to `SYNC-2W v4` or `C5+ v2.0` high-speed UART and auto-reverts to `115200 + QUIET_HIZ`) |
| Host G4 / BCM23 Contract | **Strictly Disabled (`rst = -1`, `ADV G4 / Pi BCM23 = INPUT`)** — host firmware must never drive `G4 / BCM23` to reset C5; all companion recovery uses the 2-wire `G5/G6` (`BCM7/BCM22`) soft protocol for zero-fork cross-batch compatibility |
| GNSS Bus | Dedicated AT6668 LNA GNSS on `EXT #12/#14` (`ADV G13/G15`, `CardputerZero /dev/serial0` `BCM14/15`, `115200 8N1` NMEA) |
| Status LED | None (`#LED,none` lock; `GPIO27` strapping pin is never initialized or driven) |

> **Dual-Power Protection Note**: Scout Cap v1.0 includes hardware reverse-current protection (`D_VBUS` B5819W Schottky diode on USB-C VBUS + `1 kΩ` series resistors on all four EXT UART lines), paired with host-side reverse-current protection (`SS34` on Cardputer-ADV; `U23 AW35112FDR` full-time RCP on CardputerZero). Simultaneous 14-pin header and USB-C connection is hardware-protected and bench-verified (`16/16 PASS`, `vcgencmd get_throttled == 0x0`) for firmware updates, serial telemetry, and concurrent top-header GNSS + USB-C C5 operation. Switch the host OFF before seating or removing the 14-pin header.

---

## Flashing Official Stable Release (`scout-cap-v0.4.1`)

### Option 1: Browser Web Flasher (Recommended)

Open **[flash.pingequa.com/devices/scout-cap](https://flash.pingequa.com/devices/scout-cap)** in Chrome, Edge, or desktop Firefox 151+ (Web Serial). The flasher verifies SHA-256 checksums and writes all four segments (`0x2000`, `0x8000`, `0xe000`, `0x10000`), preserving NVS settings and automatically migrating legacy `v1.x` default partitions to `huge_app` (`3 MB` `app0`).

### Option 2: `esptool` CLI

1. Download the release assets from [GitHub Releases](https://github.com/pingequalab/scout-cap-firmware/releases/tag/scout-cap-v0.4.1) (or from [`esp32-c5-companion v0.4.1`](https://github.com/pingequalab/esp32-c5-companion/releases/tag/v0.4.1) for all 6 ESP32-C5 board targets) and verify with `shasum -a 256 -c SHA256SUMS.txt`.
2. Flash the full 4 MB merged image (recommended for clean installs or recovery):
   ```bash
   # esptool >= 5.0 (for esptool.py v4.x, replace write-flash with write_flash)
   esptool --chip esp32c5 --port <PORT> --baud 921600 \
     --before default-reset --after watchdog-reset \
     write-flash --flash-mode dio --flash-freq 80m --flash-size 4MB \
     0x0 scout-cap-v0.4.1.merged.bin
   ```

Individual segment map for `scout-cap-v0.4.1` (identical offsets to `v0.2.0`):

| File | Flash Offset | Role |
|---|---|---|
| `scout-cap-v0.4.1.bootloader.bin` | `0x2000` | ESP32-C5 Bootloader (`DIO`, `80 MHz`, `4 MB`) |
| `scout-cap-v0.4.1.partitions.bin` | `0x8000` | `huge_app` 4 MB partition table (`nvs @0x9000`, `otadata @0xe000`, `app0 @0x10000` 3 MB) |
| `boot_app0.bin` | `0xe000` | OTA data initial image |
| `scout-cap-v0.4.1.app.bin` | `0x10000` | Application binary (`PINGEQUA-scout-cap 0.4.1`) |
| `scout-cap-v0.4.1.merged.bin` | `0x0` | Full 4 MB factory/recovery image |

> **Post-Flash Reboot Note (`ESP32-C5` Native USB)**: After Web Serial flashing or if `hard-reset` lands in `boot:0x28` download mode, unplug and replug the USB-C cable (or use `--after watchdog-reset` in `esptool`) for a clean cold boot.

---

## Verifying Over USB-CDC Serial (`115200 8N1`)

Send any protocol command terminated with `\n`:

```text
PING        -> PONG scoutCapFw=0.4.1
IDENT       -> PINGEQUA|brand=PINGEQUA|device=scout-cap|...|hwRev=v1.0|fw=0.4.1|...
pork_caps   -> pork_caps|proto=1|file_get=0|gps=0|fw=c5-companion
C5+HELLO    -> @OK	C5P	1.0	ESP32-C5	2G,5G
#HELLO      -> @H,1,<node_id>,0.4.1,<rev>,4,0,scout-c5,wifi24+wifi5+compat+noled+ble+espnow+hub+obsclock1,...*<crc>
```

---

## Repository Layout

- **`README.md`**: Official Scout Cap v1.0 firmware documentation, release channels, hardware reference, and flashing guide.
- **[`docs/cardputerzero-quartermaster.md`](docs/cardputerzero-quartermaster.md)** & **[`docs/cardputerzero-quartermaster.json`](docs/cardputerzero-quartermaster.json)**: Contributed Quartermaster GPIO FLOW engineering reference and acceptance contract for CardputerZero.
- **[`firmware/scout-cap-c5/`](firmware/scout-cap-c5/)**: Archived legacy single-protocol Evil-only source (`scout-cap-v1.0.0` / `scout-cap-v1.1.0`), kept unmodified for historical release reproducibility. Active multi-protocol firmware source (`v0.2.0` and later) lives in **[`pingequalab/esp32-c5-companion`](https://github.com/pingequalab/esp32-c5-companion)**.

---

## RF Compliance Boundary

Legacy text protocols (`Evil`, `Marauder-Lite`, `M5PORKCHOP`, `C5+ v1.0`) refuse offensive/jamming commands (`deauth`, `attack`, `beaconspam`, `DEAUTH ON`), keep promiscuous sniffing strictly receive-only (`0 TX`), and enforce passive-only scanning on DFS (`52–144`), `12–14`, and `169–177`. Under `C5+ v2.0`, optional controlled non-DFS laboratory frame transmission is gated by `C5C_ENABLE_RESEARCH_TX` and four non-bypassable guards (DFS lockout, `3 s` challenge-response lease, `<= 20 fps` rate limit, and dead-man switch — see [`esp32-c5-companion`](https://github.com/pingequalab/esp32-c5-companion#licensing--rf-compliance-boundary)). Firmware alone carries no standalone FCC ID, CE, or SRRC hardware certification; end-product RF compliance and regulatory certification remain the responsibility of the hardware integrator and end user.
