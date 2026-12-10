#!/usr/bin/env python3
"""Static & binary artifact verification gate for Scout Cap ESP32-C5 firmware."""

from __future__ import annotations

import hashlib
import json
import pathlib
import re
import struct
import sys

FW_VERSION = "1.1.0"
MAX_FLASH_BYTES = 4 * 1024 * 1024
APP0_MAX_BYTES = 0x140000  # default.csv app0 partition size (1,310,720 bytes)

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
RELEASE_DIR = REPO_ROOT / "release" / "firmware" / f"scout-cap-v{FW_VERSION}"
INO_PATH = SCRIPT_DIR / "scout-cap-c5.ino"
NEO_PATH = SCRIPT_DIR / "Adafruit_NeoPixel.h"
BUILD_SH_PATH = SCRIPT_DIR / "build.sh"

EXPECTED_BINS = {
    f"scout-cap-v{FW_VERSION}.bootloader.bin": 0x2000,
    f"scout-cap-v{FW_VERSION}.partitions.bin": 0x8000,
    "boot_app0.bin": 0xE000,
    f"scout-cap-v{FW_VERSION}.app.bin": 0x10000,
    f"scout-cap-v{FW_VERSION}.merged.bin": 0x0,
}

EXPECTED_RELEASE_FILES = set(EXPECTED_BINS.keys()) | {"manifest.sha256", "build-info.json"}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class GateChecker:
    def __init__(self) -> None:
        self.failures: list[str] = []
        self.passes: list[str] = []

    def check(self, cond: bool, name: str, detail: str = "") -> None:
        if cond:
            self.passes.append(f"[PASS] {name}" + (f" ({detail})" if detail else ""))
        else:
            self.failures.append(f"[FAIL] {name}" + (f" ({detail})" if detail else ""))


def extract_function(src: str, signature_prefix: str) -> str:
    pos = 0
    while True:
        idx = src.find(signature_prefix, pos)
        if idx < 0:
            return ""
        # Find closing ')' of parameter list, then check whether '{' follows (definition)
        # or ';' follows (forward declaration).
        paren_close = src.find(")", idx)
        if paren_close < 0:
            return ""
        tail = src[paren_close + 1 :].lstrip()
        if not tail.startswith("{"):
            pos = paren_close + 1
            continue
        brace_start = src.find("{", paren_close + 1)
        depth = 0
        for i in range(brace_start, len(src)):
            ch = src[i]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    return src[idx : i + 1]
        return ""


def parse_partition_table(pt_bytes: bytes) -> list[dict[str, object]]:
    entries: list[dict[str, object]] = []
    for off in range(0, len(pt_bytes) - 31, 32):
        magic, ptype, subtype, offset, size, raw_name, flags = struct.unpack_from(
            "<HBBII16sI", pt_bytes, off
        )
        if magic == 0xFFFF:
            break
        if magic == 0x50AA:  # bytes 0xAA, 0x50 on flash
            name = raw_name.split(b"\x00", 1)[0].decode("ascii", errors="replace")
            entries.append(
                {
                    "type": ptype,
                    "subtype": subtype,
                    "offset": offset,
                    "size": size,
                    "name": name,
                    "flags": flags,
                }
            )
    return entries


def verify_binaries(gate: GateChecker) -> None:
    gate.check(RELEASE_DIR.is_dir(), "release dir exists", str(RELEASE_DIR))
    if not RELEASE_DIR.is_dir():
        return

    actual_files = {p.name for p in RELEASE_DIR.iterdir() if p.is_file()}
    gate.check(
        actual_files == EXPECTED_RELEASE_FILES,
        "release dir exact file set",
        f"extra={sorted(actual_files - EXPECTED_RELEASE_FILES)}, missing={sorted(EXPECTED_RELEASE_FILES - actual_files)}",
    )

    bin_data: dict[str, bytes] = {}
    for fname in EXPECTED_BINS:
        fp = RELEASE_DIR / fname
        if fp.is_file():
            bin_data[fname] = fp.read_bytes()
        gate.check(fp.is_file() and fp.stat().st_size > 0, f"artifact present: {fname}")

    if len(bin_data) != len(EXPECTED_BINS):
        return

    # Verify manifest.sha256
    manifest_path = RELEASE_DIR / "manifest.sha256"
    manifest_map: dict[str, str] = {}
    for line in manifest_path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) == 2:
            manifest_map[parts[1].lstrip("*")] = parts[0]
    gate.check(
        set(manifest_map.keys()) == set(EXPECTED_BINS.keys()),
        "manifest.sha256 covers all 5 binaries",
        f"count={len(manifest_map)}",
    )
    for fname, data in bin_data.items():
        digest = sha256_bytes(data)
        gate.check(
            manifest_map.get(fname) == digest,
            f"manifest sha256 matches {fname}",
            digest[:12],
        )

    # Verify build-info.json
    meta = json.loads((RELEASE_DIR / "build-info.json").read_text(encoding="utf-8"))
    gate.check(meta.get("version") == FW_VERSION, "build-info version", str(meta.get("version")))
    gate.check(meta.get("flash_size") == "4MB", "build-info flash_size=4MB")
    gate.check("CDCOnBoot=cdc" in str(meta.get("fqbn", "")), "build-info FQBN locks CDCOnBoot=cdc")
    meta_artifacts = {a["name"]: a for a in meta.get("artifacts", [])}
    for fname, data in bin_data.items():
        entry = meta_artifacts.get(fname, {})
        gate.check(
            entry.get("sha256") == sha256_bytes(data) and entry.get("size") == len(data),
            f"build-info digest & size match {fname}",
            f"{len(data)} B",
        )
    meta_sources = meta.get("sources_sha256", {})
    for src_name in ("scout-cap-c5.ino", "Adafruit_NeoPixel.h", "build.sh", "verify_build.py"):
        sp = SCRIPT_DIR / src_name
        actual_src_sha = sha256_bytes(sp.read_bytes()) if sp.is_file() else ""
        gate.check(
            meta_sources.get(src_name) == actual_src_sha and len(actual_src_sha) == 64,
            f"build-info sources_sha256 matches {src_name}",
            actual_src_sha[:12],
        )

    bl = bin_data[f"scout-cap-v{FW_VERSION}.bootloader.bin"]
    pt = bin_data[f"scout-cap-v{FW_VERSION}.partitions.bin"]
    ba = bin_data["boot_app0.bin"]
    app = bin_data[f"scout-cap-v{FW_VERSION}.app.bin"]
    merged = bin_data[f"scout-cap-v{FW_VERSION}.merged.bin"]

    # Size & header checks
    gate.check(
        0x10000 + len(app) <= len(merged) <= MAX_FLASH_BYTES,
        "merged.bin <= 4MB and covers app",
        f"{len(merged)} B / {MAX_FLASH_BYTES} B",
    )
    gate.check(
        len(app) <= APP0_MAX_BYTES,
        "app.bin fits within app0 (0x140000)",
        f"{len(app)} B / {APP0_MAX_BYTES} B ({len(app) * 100.0 / APP0_MAX_BYTES:.1f}%)",
    )
    gate.check(bl[0] == 0xE9, "bootloader ESP image magic 0xE9", f"0x{bl[0]:02x}")
    gate.check(bl[2] == 0x02, "bootloader SPI flash mode DIO (0x02)", f"0x{bl[2]:02x}")
    gate.check((bl[3] >> 4) == 0x2, "bootloader flash size header 4MB (nibble 0x2)", f"0x{bl[3]:02x}")
    gate.check(app[0] == 0xE9, "app ESP image magic 0xE9", f"0x{app[0]:02x}")

    # Partition table magic at 0x8000 (bytes 0xAA, 0x50)
    gate.check(pt[:2] == b"\xaa\x50", "partitions.bin magic 0xAA50", pt[:2].hex())
    gate.check(
        merged[0x8000:0x8002] == b"\xaa\x50",
        "merged.bin @0x8000 == 0xAA50",
        merged[0x8000:0x8002].hex(),
    )

    entries = parse_partition_table(pt)
    by_name = {str(e["name"]): e for e in entries}
    gate.check(
        "nvs" in by_name and by_name["nvs"]["offset"] == 0x9000,
        "partition table nvs @0x9000",
        str(by_name.get("nvs")),
    )
    gate.check(
        "otadata" in by_name and by_name["otadata"]["offset"] == 0xE000,
        "partition table otadata @0xe000",
        str(by_name.get("otadata")),
    )
    gate.check(
        "app0" in by_name
        and by_name["app0"]["offset"] == 0x10000
        and by_name["app0"]["size"] == APP0_MAX_BYTES,
        "partition table app0 @0x10000 (0x140000)",
        str(by_name.get("app0")),
    )

    # Byte-for-byte alignment between split binaries and merged.bin
    for fname, off in EXPECTED_BINS.items():
        if off == 0:
            continue
        blob = bin_data[fname]
        gate.check(
            merged[off : off + len(blob)] == blob,
            f"merged.bin @{hex(off)} matches {fname} byte-for-byte",
            f"{len(blob)} B",
        )

    # Embedded binary markers (USB-CDC HWCDC + firmware self-ID + exact FW_VERSION)
    for token in (
        b"ARDUINO_HW_CDC_EVENTS",
        b"CDCOnBoot=cdc",
        b"scoutCapFw",
        b"scSchema",
        b"PONG scoutCapFw=",
        b"PINGEQUA|brand=",
        f"{FW_VERSION}\x00".encode("ascii"),
        b"QUIET_HIZ",
    ):
        gate.check(
            token in app and token in merged,
            f"binary contains marker {token!r}",
        )

    elf_path = SCRIPT_DIR / ".build" / "scout-cap-c5.ino.elf"
    if elf_path.is_file():
        elf_bytes = elf_path.read_bytes()
        gate.check(
            b"_ZN5HWCDC9availableEv" in elf_bytes and b"_ZN5HWCDC4readEv" in elf_bytes,
            "ELF links HWCDC native USB-Serial/JTAG driver symbols",
        )


def verify_six_fixes(gate: GateChecker) -> None:
    ino = INO_PATH.read_text(encoding="utf-8")
    neo = NEO_PATH.read_text(encoding="utf-8")
    build_sh = BUILD_SH_PATH.read_text(encoding="utf-8")

    # Fix 1: Safe passive Wardriving defaults across globals, loadState, resetState
    load_fn = extract_function(ino, "static void loadState()")
    reset_fn = extract_function(ino, "static void resetState()")
    save_fn = extract_function(ino, "static void saveState()")

    gate.check(
        bool(re.search(r"static bool wardEnabled\s*=\s*true;", ino))
        and bool(re.search(r"static bool scanRunning\s*=\s*true;", ino))
        and bool(re.search(r"static bool deauthEnabled\s*=\s*false;", ino))
        and bool(re.search(r"static bool sniffEnabled\s*=\s*false;", ino))
        and bool(re.search(r"static bool sniffSendEspNowEnabled\s*=\s*false;", ino))
        and bool(re.search(r"static BandMode bandMode\s*=\s*BAND_ALL;", ino))
        and bool(re.search(r"static uint8_t espNowChannel\s*=\s*1;", ino)),
        "Fix 1a: global defaults are safe passive Wardriving",
    )
    gate.check(
        'prefs.getBool("wardEn", true)' in load_fn
        and 'prefs.getBool("scanRun", true)' in load_fn
        and 'prefs.getBool("deauthEn", false)' in load_fn
        and 'prefs.getBool("sniffEn", false)' in load_fn
        and 'prefs.getBool("sniffSendEn", false)' in load_fn,
        "Fix 1b: loadState() fallback defaults are safe passive Wardriving",
    )
    gate.check(
        bool(re.search(r"wardEnabled\s*=\s*true;", reset_fn))
        and bool(re.search(r"scanRunning\s*=\s*true;", reset_fn))
        and bool(re.search(r"deauthEnabled\s*=\s*false;", reset_fn))
        and bool(re.search(r"sniffEnabled\s*=\s*false;", reset_fn))
        and bool(re.search(r"sniffSendEspNowEnabled\s*=\s*false;", reset_fn))
        and bool(re.search(r"bandMode\s*=\s*BAND_ALL;", reset_fn))
        and bool(re.search(r"espNowChannel\s*=\s*1;", reset_fn)),
        "Fix 1c: resetState() restores safe passive Wardriving defaults",
    )

    # Fix 2: DEAUTH ON & SNIFF ON clear wardEnabled=false
    handle_fn = extract_function(ino, "static void handleCommand(")
    deauth_block = re.search(r"// DEAUTH ON\|OFF.*?saveState\(\);\s*return;\s*\}", handle_fn, re.S)
    sniff_block = re.search(r"// SNIFF ON\|OFF.*?saveState\(\);\s*return;\s*\}", handle_fn, re.S)
    gate.check(
        deauth_block is not None and "if (deauthEnabled) { wardEnabled = false; }" in deauth_block.group(0),
        "Fix 2a: DEAUTH ON clears wardEnabled=false",
    )
    gate.check(
        sniff_block is not None and "if (sniffEnabled) { wardEnabled = false; }" in sniff_block.group(0),
        "Fix 2b: SNIFF ON clears wardEnabled=false",
    )

    # Fix 3: 5 GHz EAPOL TX switches to 2.4G ch1 before sending and restores scan channel only after all fragments finish
    sniffer_cb = extract_function(ino, "static void wifi_sniffer_packet_handler(")
    dispatch_fn = extract_function(ino, "static void dispatchCapturedHandshake(")
    send_q_fn = extract_function(ino, "static void sendQueuedFragmentsOnCh1()")
    pos_ch1 = dispatch_fn.find("setBandForChannel(kEspNowTxChannel);")
    pos_send = dispatch_fn.find("sendQueuedFragmentsOnCh1();")
    pos_restore = dispatch_fn.find("setBandForChannel(actualChan);")
    gate.check(
        pos_ch1 >= 0 and pos_send > pos_ch1 and pos_restore > pos_send,
        "Fix 3a: dispatchCapturedHandshake switches to ch1 before TX and restores actualChan after all fragments",
        f"pos_ch1={pos_ch1}, pos_send={pos_send}, pos_restore={pos_restore}",
    )
    gate.check(
        "esp_now_deinit" not in sniffer_cb
        and "esp_now_init" not in sniffer_cb
        and "len > MAX_FRAME_SIZE" in sniffer_cb,
        "Fix 3b: sniffer RX callback avoids esp_now reinit & enforces MAX_FRAME_SIZE bounds",
    )
    gate.check(
        "while (fragmentQueueStart != fragmentQueueEnd)" in send_q_fn
        and "kFragTxTimeoutMs" in send_q_fn,
        "Fix 3c: fragment drain loop sends full queue on ch1 with bounded timeout",
    )

    # Fix 4: UART1 TX (GPIO7) Hi-Z silent by default + on-demand wake + QUIET / idle detach
    setup_fn = extract_function(ino, "void setup()")
    loop_fn = extract_function(ino, "void loop()")
    detach_fn = extract_function(ino, "static void uartTxDetach()")
    attach_fn = extract_function(ino, "static void uartTxAttach()")
    gate.check(
        "pinMode(TX_PIN, INPUT);" in setup_fn
        and "SerialUART.begin(115200, SERIAL_8N1, RX_PIN, -1);" in setup_fn
        and "SerialUART.begin(115200, SERIAL_8N1, RX_PIN, TX_PIN)" not in ino,
        "Fix 4a: setup() leaves GPIO7 as Hi-Z INPUT and starts UART1 RX-only",
    )
    gate.check(
        "if (!SerialUART.setPins(RX_PIN, TX_PIN)) return;" in attach_fn
        and "SerialUART.flush(true);" in detach_fn
        and "pinMode(TX_PIN, INPUT);" in detach_fn,
        "Fix 4b: uartTxAttach/uartTxDetach wake on demand and flush before returning Hi-Z",
    )
    gate.check(
        "if (origin == ORIGIN_UART && !isKnownCommand(" in handle_fn
        and 'upper == "QUIET"' in handle_fn
        and "uartTxPollIdle();" in loop_fn,
        "Fix 4c: UART1 filters noise, supports QUIET, and polls idle Hi-Z release",
    )

    # Fix 5: USB CDC On Boot locked + GPIO27 untouched
    gate.check(
        "CDCOnBoot=cdc" in build_sh
        and "FlashSize=4M" in build_sh
        and "PSRAM=disabled" in build_sh,
        "Fix 5a: build.sh locks CDCOnBoot=cdc, FlashSize=4M, PSRAM=disabled",
    )
    gate.check(
        '#include "Adafruit_NeoPixel.h"' in ino
        and "#define LED_PIN -1" in ino
        and not re.search(r"#define\s+LED_PIN\s+27\b", ino)
        and "led.begin(" not in ino
        and "led.show(" not in ino
        and not re.search(r"\b(pinMode|digitalWrite|gpio_set_direction)\s*\(\s*27\b", ino)
        and "Adafruit_NeoPixel(" in neo
        and "void show() {}" in neo,
        "Fix 5b: GPIO27 strap pin is never initialized or driven",
    )

    # Fix 6: NVS schema guard + INFO scoutCapFw + read-only PING
    info_fn = extract_function(ino, "static void printInfoConfig(")
    ping_block = re.search(r"// PING:.*?return;\s*\}", handle_fn, re.S)
    gate.check(
        'prefs.putUChar("scSchema", kScoutCapNvsSchema);' in save_fn
        and 'prefs.getUChar("scSchema", 0)' in load_fn
        and "if (schema != kScoutCapNvsSchema)" in load_fn
        and "resetState();" in load_fn,
        "Fix 6a: NVS scSchema=1 guard resets legacy/upstream NVS to safe defaults",
    )
    gate.check(
        'outPrint("scoutCapFw: ");' in info_fn
        and f'kScoutCapFwVersion = "{FW_VERSION}"' in ino
        and f'FW_VERSION="{FW_VERSION}"' in build_sh,
        f"Fix 6b: INFO prints scoutCapFw: {FW_VERSION} and matches build.sh",
    )
    gate.check(
        ping_block is not None
        and "saveState" not in ping_block.group(0)
        and "scanRunning" not in ping_block.group(0)
        and 'PONG scoutCapFw=' in ping_block.group(0),
        "Fix 6c: PING is strictly read-only with zero side effects",
    )

    # Fix 7: v1.1.0 High-speed dual-band bitmap Wardriving engine invariants (anti-false-green regex/AST checks)
    bitmap_scan_fn = extract_function(ino, "static int runWardBitmapScan(")
    batch_tx_fn = extract_function(ino, "static int sendWardBatchOverEspNow(")
    build_batch_fn = extract_function(ino, "static bool buildNextWardBatch(")
    add_mask_fn = extract_function(ino, "static void addChanMaskIfActive(")
    sanitize_fn = extract_function(ino, "static void sanitizeSsid(")
    parse_int_fn = extract_function(ino, "static bool parseStrictInt(")

    gate.check(
        "esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO);" in setup_fn
        and bool(re.search(r"cfg\.channel\s*=\s*0;", bitmap_scan_fn))
        and bool(re.search(r"cfg\.scan_time\.active\.min\s*=\s*wardActiveMinMs;", bitmap_scan_fn))
        and bool(re.search(r"cfg\.scan_time\.active\.max\s*=\s*wardActiveMaxMs;", bitmap_scan_fn))
        and bool(re.search(r"cfg\.scan_time\.passive\s*=\s*wardPassiveMs;", bitmap_scan_fn))
        and bool(
            re.search(
                r"cfg\.channel_bitmap\.ghz_2_channels\s*=\s*\(mask2g\s*!=\s*0\)\s*\?\s*mask2g\s*:\s*\(uint16_t\)BIT\(0\);",
                bitmap_scan_fn,
            )
        )
        and bool(
            re.search(
                r"cfg\.channel_bitmap\.ghz_5_channels\s*=\s*\(mask5g\s*!=\s*0\)\s*\?\s*mask5g\s*:\s*\(uint32_t\)BIT\(0\);",
                bitmap_scan_fn,
            )
        )
        and "esp_wifi_scan_start(&cfg, true)" in bitmap_scan_fn
        and "esp_wifi_scan_get_ap_records(&count, gWardScanBuf)" in bitmap_scan_fn
        and "CHANNEL_TO_BIT(ch)" in add_mask_fn
        and "bit == BIT(0)" in add_mask_fn,
        "Fix 7a: bitmap scan enforces WIFI_BAND_MODE_AUTO, channel=0, exact BIT(0) bypass polarity & CHANNEL_TO_BIT guard",
    )
    gate.check(
        bool(re.search(r"static uint16_t\s+wardActiveMinMs\s*=\s*30;", ino))
        and bool(re.search(r"static uint16_t\s+wardActiveMaxMs\s*=\s*85;", ino))
        and bool(re.search(r"static uint16_t\s+wardPassiveMs\s*=\s*120;", ino))
        and bool(re.search(r"static uint16_t\s+wardTxPaceMs\s*=\s*18;", ino))
        and bool(re.search(r"static uint8_t\s+wardRssiDeltaDb\s*=\s*8;", ino))
        and bool(re.search(r"wardActiveMinMs\s*=\s*30;", reset_fn))
        and bool(re.search(r"wardPassiveMs\s*=\s*120;", reset_fn))
        and bool(re.search(r"wardTxPaceMs\s*=\s*18;", reset_fn))
        and 'prefs.getUShort("dwellMin", 30)' in load_fn
        and 'prefs.getUShort("txPaceMs", 18)' in load_fn
        and "if (dPas < 50)" in load_fn
        and "if (wardHistoryReset > 3600000UL)" in load_fn
        and "v < 0 || v > 3600000L" in handle_fn
        and "vMin < 10 || vMin > 500 || vMax < vMin || vMax < 20 || vMax > 1000 || vPas < 50 || vPas > 1000" in handle_fn
        and "v < 0 || v > 100" in handle_fn
        and "v < 0 || v > 40" in handle_fn,
        "Fix 7b: regulatory-safe dwell (30/85/120 ms), TX pacing (18 ms), resetState defaults, loadState clamp & handleCommand bounds",
    )
    gate.check(
        "#define MAC_HISTORY_LEN 512" in ino
        and "struct WardCacheEntry" in ino
        and "static_assert(sizeof(struct_message) == 124," in ino
        and "shouldSendWardAp(" in batch_tx_fn
        and "recordWardApSent(" in batch_tx_fn
        and "kWardRssiBoostMinGapMs" in ino,
        "Fix 7c: 512-slot static sliding-TTL dedup cache, 124B struct_message assert & RSSI boost re-report",
    )
    # Verify in-flight TX wait loop does NOT call readSerialLines() (re-entrancy guard)
    inflight_match = re.search(r"while\s*\(!wardTxDone.*?\}", batch_tx_fn, re.S)
    gate.check(
        "setBandForChannel(kEspNowTxChannel);" in batch_tx_fn
        and "esp_wifi_set_channel(kEspNowTxChannel, WIFI_SECOND_CHAN_NONE);" in batch_tx_fn
        and "uint32_t batchEpoch = gWardStateEpoch;" in batch_tx_fn
        and "gWardStateEpoch != batchEpoch" in batch_tx_fn
        and inflight_match is not None
        and "readSerialLines" not in inflight_match.group(0)
        and "sanitizeSsid(ap.ssid, msg.ssid, sizeof(msg.ssid));" in batch_tx_fn
        and "c < 0x20 || c == 0x7F || c == '|'" in sanitize_fn
        and "out[i] = '\\0';" in sanitize_fn
        and "strtol(" in parse_int_fn
        and "kMaxFastDfsPerBatch" in build_batch_fn
        and "isDfsChannelHot(" in build_batch_fn,
        "Fix 7d: epoch re-entrancy guard, no serial polling during in-flight TX, SSID sanitization, strict int parser & DFS batch cap",
    )
    gate.check(
        'outPrint("scanMode: ");' in info_fn
        and 'outPrintf("dwellMs:' in info_fn
        and 'outPrint("txPaceMs: ");' in info_fn
        and 'outPrint("rssiDeltaDb: ");' in info_fn
        and 'outPrint("lastCycleMs: ");' in info_fn,
        "Fix 7e: INFO reports v1.1.0 scan engine telemetry fields",
    )

    # Fix 8: PINGEQUA brand identity, aftersales metadata & esp_app_desc_t binary stamp
    ident_fn = extract_function(ino, "static void printDeviceIdentity(")
    known_cmd_fn = extract_function(ino, "static bool isKnownCommand(")
    ident_block = re.search(r"// IDENT / WHOAMI:.*?return;\s*\}", handle_fn, re.S)
    gate.check(
        'kScoutCapBrand      = "PINGEQUA"' in ino
        and 'kScoutCapProduct    = "Scout Cap"' in ino
        and 'kScoutCapDeviceId   = "scout-cap"' in ino
        and 'kScoutCapFlashUrl   = "https://flash.pingequa.com/devices/scout-cap"' in ino
        and 'kScoutCapSupportUrl = "https://www.pingequa.com"' in ino
        and 'frame.type.equalsIgnoreCase("IDENT")' in known_cmd_fn
        and 'frame.type.equalsIgnoreCase("WHOAMI")' in known_cmd_fn
        and 'upper == "IDENT" || upper == "WHOAMI"' in known_cmd_fn
        and 'outPrint("PINGEQUA|brand=");' in ident_fn
        and 'outPrint("|device=");' in ident_fn
        and 'outPrint("|fw=");' in ident_fn
        and "if (framed && frame)" in ident_fn
        and "sendAck(*frame, payload);" in ident_fn
        and "saveState" not in ident_fn
        and "resetState" not in ident_fn
        and "esp_wifi_set_" not in ident_fn
        and "uartTxAttach" not in ident_fn
        and ident_block is not None
        and "saveState" not in ident_block.group(0)
        and "scanRunning" not in ident_block.group(0),
        "Fix 8a: IDENT/WHOAMI is registered in isKnownCommand, read-only, and emits framed/plain PINGEQUA identity",
    )
    gate.check(
        'outPrint("brand: ");' in info_fn
        and 'outPrint("product: ");' in info_fn
        and 'outPrint("deviceId: ");' in info_fn
        and 'outPrint("deviceMac: ");' in info_fn
        and 'outPrint("flashUrl: ");' in info_fn
        and 'outPrint("supportUrl: ");' in info_fn
        and 'Serial.printf("PINGEQUA|boot|brand=%s|device=%s|' in setup_fn
        and '|fw=%s|' in setup_fn
        and not re.search(r'(?:outPrint|outPrintf|SerialUART\.[a-zA-Z0-9_]+)\s*\([^;]*PINGEQUA\|boot', ino),
        "Fix 8b: INFO exposes brand/support metadata & USB boot banner never writes UART1",
    )
    app_bytes = (RELEASE_DIR / f"scout-cap-v{FW_VERSION}.app.bin").read_bytes()
    merged_bytes = (RELEASE_DIR / f"scout-cap-v{FW_VERSION}.merged.bin").read_bytes()
    desc_magic = struct.unpack_from("<I", app_bytes, 0x20)[0]
    desc_ver = app_bytes[0x30:0x50].split(b"\x00", 1)[0].decode("ascii", errors="replace")
    desc_proj = app_bytes[0x50:0x70].split(b"\x00", 1)[0].decode("ascii", errors="replace")
    # Re-verify XOR checksum and SHA-256 footer on patched app.bin
    seg_cnt = app_bytes[1]
    hash_appended = app_bytes[23]
    pos = 24
    xor_sum = 0xEF
    seg_bounds_ok = True
    for _ in range(seg_cnt):
        if pos + 8 > len(app_bytes):
            seg_bounds_ok = False
            break
        _la, slen = struct.unpack_from("<II", app_bytes, pos)
        pos += 8
        if pos + slen > len(app_bytes):
            seg_bounds_ok = False
            break
        for b in app_bytes[pos : pos + slen]:
            xor_sum ^= b
        pos += slen
    ck_off = ((pos + 16) // 16) * 16 - 1
    ck_ok = seg_bounds_ok and ck_off < len(app_bytes) and app_bytes[ck_off] == xor_sum
    hash_ok = (
        hash_appended == 1
        and len(app_bytes) == ck_off + 33
        and hashlib.sha256(app_bytes[: ck_off + 1]).digest() == app_bytes[ck_off + 1 : ck_off + 33]
    )
    merged_match = merged_bytes[0x10000 : 0x10000 + len(app_bytes)] == app_bytes
    gate.check(
        desc_magic == 0xABCD5432
        and desc_proj == "PINGEQUA-scout-cap"
        and desc_ver == FW_VERSION
        and ck_ok
        and hash_ok
        and merged_match,
        f"Fix 8c: esp_app_desc_t stamped ({desc_proj} {desc_ver}) with valid XOR checksum, SHA-256 & merged.bin sync",
        f"magic={desc_magic:#x}, proj={desc_proj!r}, ver={desc_ver!r}, ck_ok={ck_ok}, hash_ok={hash_ok}, merged_match={merged_match}",
    )


def main() -> int:
    gate = GateChecker()
    verify_binaries(gate)
    verify_six_fixes(gate)

    for msg in gate.passes:
        print(msg)
    for msg in gate.failures:
        print(msg, file=sys.stderr)

    print(f"\nSummary: {len(gate.passes)} passed, {len(gate.failures)} failed")
    return 0 if not gate.failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
