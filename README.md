# Evil-M5Project Official ESP32-C5 Firmware — Tuned for PINGEQUA Scout Cap

> **Upstream Origin (Official Firmware):** This is **not** a separate third-party firmware — it is the **official [`7h30th3r0n3/Evil-M5Project`](https://github.com/7h30th3r0n3/Evil-M5Project) ESP32-C5 companion firmware** (`slave/C5-Slave/slave_unified_C5.ino`, MIT License by `7h30th3r0n3`), lightly tuned for the **PINGEQUA Scout Cap** (`ESP32-C5HF4`, 4 MB Flash) expansion module for the **M5Stack Cardputer-ADV**.

All wire protocols, serial commands, and 124-byte ESP-NOW payloads remain **100% compatible with official Evil-Cardputer** (`v1.5.9` and compatible masters). PINGEQUA's changes are strictly limited to targeted hardware-safety, default-config, scan-pacing, and Web Serial auto-detection refinements listed below.

- **Official Upstream Project**: [7h30th3r0n3/Evil-M5Project](https://github.com/7h30th3r0n3/Evil-M5Project) (`slave/C5-Slave/slave_unified_C5.ino`, MIT License by `7h30th3r0n3`)
- **Web Flasher**: [flash.pingequa.com/devices/scout-cap](https://flash.pingequa.com/devices/scout-cap)
- **Releases & SHA-256 Checksums**: [GitHub Releases](https://github.com/pingequalab/scout-cap-firmware/releases)
- **Hardware Support**: [www.pingequa.com](https://www.pingequa.com)
- **License**: MIT (see [`LICENSE`](LICENSE))

---

## Hardware Target (Scout Cap)

| Parameter | Specification |
|---|---|
| SoC | `ESP32-C5HF4` (dual-band 2.4 GHz / 5 GHz Wi-Fi 6, 48 MHz XTAL) |
| Flash / PSRAM | **4 MB** SPI Flash (`DIO`, `80 MHz`), no PSRAM |
| USB Interface | Native USB-Serial/JTAG (`303A:1001`, `CDCOnBoot=cdc`) |
| Boot Button | Top-side pinhole `BOOT` (`GPIO28`); no dedicated physical `RESET` button |
| Host UART1 Link | `ADV G5 -> C5 GPIO6 (RX)`, `C5 GPIO7 (TX) -> ADV G6` (`115200 8N1`) |
| Host Reset Line | `ADV G4 -> Q_RST` (open-drain N-MOS, active-HIGH resets C5) |
| Status LED | None (`GPIO27` strapping pin is never initialized or driven) |

> **Hardware Safety Warning**
> **Always detach the Scout Cap from the Cardputer-ADV before plugging in the Scout Cap USB-C cable.** Connecting USB-C to both boards simultaneously risks dual-supply backfeed.

---

## Targeted Refinements Over Official `slave_unified_C5.ino`

This repository builds directly on the official `Evil-M5Project` ESP32-C5 slave firmware (`slave/C5-Slave/slave_unified_C5.ino`), keeping 100% command and ESP-NOW payload compatibility while applying eight targeted hardware & usability refinements for Scout Cap (v1.0.0–v1.1.0):

1. **Safe passive Wardriving defaults**: Boots with `wardEnabled=ON`, `scanRunning=ON`, `deauthEnabled=OFF`, `sniffEnabled=OFF`, `sniffSendEspNowEnabled=OFF`, `bandMode=ALL`, `espNowChannel=1`. Plug-and-play with Cardputer-ADV `21 Wardriving Master` while never transmitting unsolicited frames.
2. **Mode-switch deadlock fix**: `DEAUTH ON` and `SNIFF ON` automatically clear `wardEnabled=false` so explicit mode transitions take effect immediately.
3. **5 GHz EAPOL fragment TX channel fix**: Switches cleanly to 2.4 GHz channel 1 before draining queued ESP-NOW handshake fragments and restores the active scan channel only after the queue empties.
4. **UART1 TX (`GPIO7`) Hi-Z silent by default**: Boots RX-only (`GPIO7` kept Hi-Z `INPUT`) so scan output never interferes with other Cardputer-ADV peripherals or firmware; TX attaches on demand when a valid host command arrives and detaches back to Hi-Z on `QUIET` or 30 s idle.
5. **USB CDC On Boot + `GPIO27` strap safety**: Locks `CDCOnBoot=cdc` in the build FQBN (non-blocking when USB is unplugged) and stubs `Adafruit_NeoPixel` so `GPIO27` is never touched.
6. **NVS schema guard & read-only telemetry**: Adds `scSchema=1` NVS validation (automatically resets legacy/upstream NVS state to safe defaults), reports `scoutCapFw: 1.1.0` in `INFO`, and provides a side-effect-free `PING` command (`PONG scoutCapFw=1.1.0`).
7. **High-speed dual-band bitmap scan engine (`v1.1.0`)**: Uses native ESP-IDF `esp_wifi_scan_start` channel bitmaps (`WIFI_BAND_MODE_AUTO`, active dwell `30–85 ms` on non-DFS channels, strict passive `120 ms` dwell on DFS channels, capped at 4 DFS channels per batch), hot/cold interleaving (`SCANMODE FAST` default / `SCANMODE FULL`), single ch1 paced ESP-NOW burst TX (`txPaceMs=18 ms`), and a 512-slot static sliding-TTL deduplication cache (`15 s` TTL + `+8 dB / 3 s` proximity re-report) — cutting full dual-band cycle time from `~14.2 s` down to `~3.0 s` (`FAST`) / `~4.1 s` (`FULL`).
8. **Brand & device identity metadata (`v1.1.0`)**: Adds read-only `IDENT` / `WHOAMI` (`PINGEQUA|brand=PINGEQUA|device=scout-cap|...`), brand/support/MAC/uptime/heap fields in `INFO`, USB-CDC-only boot banner (never touches UART1 `QUIET_HIZ`), and stamps `esp_app_desc_t` (`PINGEQUA-scout-cap` / `1.1.0`) for instant Web Serial auto-detection on [flash.pingequa.com](https://flash.pingequa.com).

---

## Flashing Prebuilt Releases

### Option 1: Browser Web Flasher (Recommended)

Use [flash.pingequa.com](https://flash.pingequa.com) in Chrome or Edge (Web Serial). The flasher verifies SHA-256 checksums before writing the 4-part 4 MB image.

### Option 2: `esptool` CLI

1. **Detach** the Scout Cap from the Cardputer-ADV.
2. Hold the top-side pinhole **`BOOT`** button (`GPIO28`), plug in USB-C, then release **`BOOT`**.
3. Verify checksums against `SHA256SUMS.txt` from the release page:
   ```bash
   shasum -a 256 -c SHA256SUMS.txt
   ```
4. Flash the factory 4 MB merged image (full erase recommended when migrating from other firmware):
   ```bash
   esptool --chip esp32c5 --port /dev/cu.usbmodemXXXX --baud 460800 \
     --before default-reset --after watchdog-reset \
     erase-flash

   esptool --chip esp32c5 --port /dev/cu.usbmodemXXXX --baud 460800 \
     --before default-reset --after watchdog-reset \
     write-flash --flash-mode dio --flash-freq 80m --flash-size 4MB \
     0x0 scout-cap-v1.1.0.merged.bin
   ```

Or flash individual segments (preserving NVS):

| File | Flash Offset | Role |
|---|---|---|
| `scout-cap-v1.1.0.bootloader.bin` | `0x2000` | ESP32-C5 Bootloader (`DIO`, `80 MHz`, `4 MB`) |
| `scout-cap-v1.1.0.partitions.bin` | `0x8000` | Default 4 MB partition table (`nvs @0x9000`, `otadata @0xe000`, `app0 @0x10000`) |
| `boot_app0.bin` | `0xe000` | OTA data initial image |
| `scout-cap-v1.1.0.app.bin` | `0x10000` | Application binary (`PINGEQUA-scout-cap 1.1.0`) |
| `scout-cap-v1.1.0.merged.bin` | `0x0` | Full 4 MB factory image (for clean/production flashing) |

> **Important Post-Flash Reboot Note (`ESP32-C5` Native USB)**
> On `ESP32-C5` native USB-Serial/JTAG, a standard `hard-reset` after flashing can leave the chip in `boot:0x28` download mode. Use `--after watchdog-reset` with `esptool`, or **unplug and replug the USB-C cable** after flashing (especially after Web Serial flashing) to perform a clean cold boot.

---

## Verifying Over USB-CDC Serial

Connect to the Scout Cap USB-CDC port at `115200 8N1` and send:

```text
PING
IDENT
INFO
```

Expected response:

```text
PONG scoutCapFw=1.1.0
PINGEQUA|brand=PINGEQUA|device=scout-cap|product=Scout Cap|hw=ESP32-C5HF4-4MB|hwRev=V1.7|fw=1.1.0|mac=XX:XX:XX:XX:XX:XX|url=https://flash.pingequa.com/devices/scout-cap|support=https://www.pingequa.com
=== Info ===
brand: PINGEQUA
product: Scout Cap
deviceId: scout-cap
hardware: ESP32-C5HF4-4MB (V1.7)
...
scoutCapFw: 1.1.0
scSchema: 1
uartTxMode: QUIET_HIZ
persistence: NVS
wardEnabled: ON
scanRunning: ON
deauthEnabled: OFF
sniffEnabled: OFF
sniffSendEspNowEnabled: OFF
bandMode: ALL
...
```

Common control commands (USB-CDC or UART1 `115200 8N1`):

- `PING` — Read-only liveness check (`PONG scoutCapFw=1.1.0`)
- `IDENT` / `WHOAMI` — Read-only brand, hardware, firmware, MAC, and support identity line
- `INFO` / `CONFIG` — Print active firmware version, NVS state, scan telemetry, and channel list
- `SCANMODE FAST` / `SCANMODE FULL` — Select hot/cold interleaved fast cycle or full 38-channel sweep
- `DWELL <actMin> <actMax> <passive>` — Tune active/passive scan dwell milliseconds (regulatory clamped)
- `TXPACE <ms>` — Tune ESP-NOW burst inter-packet pacing (default `18 ms`)
- `SCAN` / `SCAN ALL` — Trigger a dual-band scan
- `BAND ALL` / `BAND 2G` / `BAND 5G` — Select active Wi-Fi bands
- `WARD ON` / `WARD OFF` — Toggle passive Wardriving ESP-NOW reporting
- `QUIET` — Immediately return UART1 TX (`GPIO7`) to Hi-Z input
- `FACTORY` / `RESET` — Restore safe passive defaults in NVS
- `HELP` — List all supported commands

---

## Building from Source

Requires [`arduino-cli`](https://arduino.github.io/arduino-cli/) with `esp32:esp32` core `3.3.12` (or compatible ESP32-C5 core) and Python 3.

```bash
./firmware/scout-cap-c5/build.sh
```

`build.sh` compiles with the locked 4 MB `CDCOnBoot=cdc` FQBN, stamps `esp_app_desc_t` (`PINGEQUA-scout-cap 1.1.0`), exports all 5 binaries + `manifest.sha256` + `build-info.json` to `release/firmware/scout-cap-v1.1.0/`, and runs `firmware/scout-cap-c5/verify_build.py` (73 static and binary gate checks).

---

## Upstream Attribution & Responsible Use

- **Official Firmware Author & Upstream Repository**: [`7h30th3r0n3/Evil-M5Project`](https://github.com/7h30th3r0n3/Evil-M5Project) by `7h30th3r0n3` (`slave/C5-Slave/slave_unified_C5.ino`, MIT License). Full credit for the core ESP32-C5 companion firmware architecture, protocol, and Evil-Cardputer integration belongs to `7h30th3r0n3`.
- **Hardware Tuning & Maintenance**: `PINGEQUA_Lab` (targeted Scout Cap hardware-safety, passive default, scan scheduling, and Web Serial identity refinements).
- This firmware is provided for **educational research, RF diagnostics, and authorized security testing** on networks you own or have explicit written permission to test. Users are solely responsible for complying with local radio-frequency and cybersecurity regulations (such as FCC Part 15, CE/RED, and equivalent local laws).
