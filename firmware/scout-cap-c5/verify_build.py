#!/usr/bin/env python3
"""Static & binary artifact verification gate for Scout Cap ESP32-C5 firmware."""

from __future__ import annotations

import hashlib
import json
import pathlib
import re
import struct
import sys

FW_VERSION = "1.0.0"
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

    # Embedded binary markers (USB-CDC HWCDC + firmware self-ID)
    for token in (
        b"ARDUINO_HW_CDC_EVENTS",
        b"CDCOnBoot=cdc",
        b"scoutCapFw",
        b"scSchema",
        b"PONG scoutCapFw=",
        b"QUIET_HIZ",
    ):
        gate.check(
            token in app and token in merged,
            f"binary contains marker {token.decode('ascii')}",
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
        and f'kScoutCapFwVersion = "{FW_VERSION}"' in ino,
        "Fix 6b: INFO prints scoutCapFw: 1.0.0",
    )
    gate.check(
        ping_block is not None
        and "saveState" not in ping_block.group(0)
        and "scanRunning" not in ping_block.group(0)
        and 'PONG scoutCapFw=' in ping_block.group(0),
        "Fix 6c: PING is strictly read-only with zero side effects",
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
