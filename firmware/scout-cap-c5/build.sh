#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

FW_VERSION="1.1.0"
BUILD_DIR="${SCRIPT_DIR}/.build"
RELEASE_DIR="${REPO_ROOT}/release/firmware/scout-cap-v${FW_VERSION}"
FQBN="esp32:esp32:esp32c5:CDCOnBoot=cdc,CPUFreq=240,FlashFreq=80,FlashMode=dio,FlashSize=4M,PartitionScheme=default,PSRAM=disabled,DebugLevel=none,EraseFlash=none,JTAGAdapter=default,ZigbeeMode=default,MatterNetwork=default"

if ! command -v arduino-cli >/dev/null 2>&1; then
  echo "ERROR: arduino-cli not found in PATH" >&2
  exit 1
fi

CORE_LINE="$(arduino-cli core list | awk '$1 == "esp32:esp32" { print $2 }')"
if [[ -z "${CORE_LINE}" ]]; then
  echo "ERROR: esp32:esp32 core is not installed in arduino-cli" >&2
  exit 1
fi

echo "==> Building Scout Cap firmware v${FW_VERSION}"
echo "    Sketch : ${SCRIPT_DIR}"
echo "    Core   : esp32:esp32 ${CORE_LINE}"
echo "    FQBN   : ${FQBN}"
echo "    Output : ${RELEASE_DIR}"

rm -rf "${BUILD_DIR}" "${RELEASE_DIR}"
mkdir -p "${BUILD_DIR}" "${RELEASE_DIR}"

arduino-cli compile \
  --fqbn "${FQBN}" \
  --warnings default \
  --output-dir "${BUILD_DIR}" \
  "${SCRIPT_DIR}"

# Locate boot_app0.bin (prefer output-dir copy, fallback to installed core path)
BOOT_APP0_SRC="${BUILD_DIR}/boot_app0.bin"
if [[ ! -f "${BOOT_APP0_SRC}" ]]; then
  BOOT_APP0_SRC="$(find "${HOME}/Library/Arduino15/packages/esp32/hardware/esp32/${CORE_LINE}" -name boot_app0.bin -print -quit 2>/dev/null || true)"
fi
if [[ -z "${BOOT_APP0_SRC}" || ! -f "${BOOT_APP0_SRC}" ]]; then
  echo "ERROR: boot_app0.bin not found" >&2
  exit 1
fi

BL_SRC="${BUILD_DIR}/scout-cap-c5.ino.bootloader.bin"
PT_SRC="${BUILD_DIR}/scout-cap-c5.ino.partitions.bin"
APP_SRC="${BUILD_DIR}/scout-cap-c5.ino.bin"
MERGED_SRC="${BUILD_DIR}/scout-cap-c5.ino.merged.bin"

for f in "${BL_SRC}" "${PT_SRC}" "${APP_SRC}" "${MERGED_SRC}"; do
  if [[ ! -f "${f}" ]]; then
    echo "ERROR: expected build artifact missing: ${f}" >&2
    exit 1
  fi
done

cp -f "${BL_SRC}"        "${RELEASE_DIR}/scout-cap-v${FW_VERSION}.bootloader.bin"
cp -f "${PT_SRC}"        "${RELEASE_DIR}/scout-cap-v${FW_VERSION}.partitions.bin"
cp -f "${BOOT_APP0_SRC}" "${RELEASE_DIR}/boot_app0.bin"
cp -f "${APP_SRC}"       "${RELEASE_DIR}/scout-cap-v${FW_VERSION}.app.bin"
cp -f "${MERGED_SRC}"    "${RELEASE_DIR}/scout-cap-v${FW_VERSION}.merged.bin"

# Stamp PINGEQUA brand metadata into ESP-IDF esp_app_desc_t (offset 0x20 in app.bin)
# and recalculate ESP32-C5 image XOR checksum + SHA-256 validation digest; mirror into merged.bin@0x10000.
python3 - "${FW_VERSION}" "${RELEASE_DIR}/scout-cap-v${FW_VERSION}.app.bin" "${RELEASE_DIR}/scout-cap-v${FW_VERSION}.merged.bin" <<'PY'
import hashlib
import pathlib
import struct
import sys

fw_version = sys.argv[1]
app_path = pathlib.Path(sys.argv[2])
merged_path = pathlib.Path(sys.argv[3])

orig_app = app_path.read_bytes()
buf = bytearray(orig_app)

if len(buf) < 0x120 or buf[0] != 0xE9:
    raise SystemExit("ERROR: invalid ESP32 image header in app.bin")

seg_count = buf[1]
hash_appended = buf[23]
app_desc_off = 0x20
magic = struct.unpack_from("<I", buf, app_desc_off)[0]
if magic != 0xABCD5432:
    raise SystemExit(f"ERROR: unexpected esp_app_desc_t magic {magic:#x} at 0x20")

def pack_fixed_str(val: str, width: int) -> bytes:
    raw = val.encode("ascii")
    if len(raw) >= width:
        raise SystemExit(f"ERROR: string too long for {width}B field: {val!r}")
    return raw + b"\x00" * (width - len(raw))

# esp_app_desc_t layout: magic(4), secure_version(4), reserv1(8), version(32), project_name(32)
buf[app_desc_off + 16 : app_desc_off + 48] = pack_fixed_str(fw_version, 32)
buf[app_desc_off + 48 : app_desc_off + 80] = pack_fixed_str("PINGEQUA-scout-cap", 32)

# Walk segments to compute ESP image XOR checksum (seed 0xEF over all segment payloads)
pos = 24
xor_sum = 0xEF
for _ in range(seg_count):
    _load_addr, seg_len = struct.unpack_from("<II", buf, pos)
    pos += 8
    seg_end = pos + seg_len
    if seg_end > len(buf):
        raise SystemExit("ERROR: truncated segment in app.bin")
    for b in buf[pos:seg_end]:
        xor_sum ^= b
    pos = seg_end

# Checksum byte sits at the last byte of the 16-byte aligned block following segments
checksum_off = ((pos + 16) // 16) * 16 - 1
expected_len = checksum_off + 1 + (32 if hash_appended == 1 else 0)
if expected_len != len(buf):
    raise SystemExit(f"ERROR: image length mismatch (expected {expected_len}, actual {len(buf)})")

buf[checksum_off] = xor_sum
if hash_appended == 1:
    digest = hashlib.sha256(bytes(buf[: checksum_off + 1])).digest()
    buf[checksum_off + 1 : checksum_off + 33] = digest

patched_app = bytes(buf)
app_path.write_bytes(patched_app)

merged = bytearray(merged_path.read_bytes())
app_flash_off = 0x10000
if merged[app_flash_off : app_flash_off + len(orig_app)] != orig_app:
    raise SystemExit("ERROR: merged.bin@0x10000 does not match original app.bin")
merged[app_flash_off : app_flash_off + len(patched_app)] = patched_app
merged_path.write_bytes(bytes(merged))
print(f"    Stamped esp_app_desc_t: project_name=PINGEQUA-scout-cap version={fw_version} checksum=0x{xor_sum:02x}")
PY

(
  cd "${RELEASE_DIR}"
  shasum -a 256 \
    "scout-cap-v${FW_VERSION}.bootloader.bin" \
    "scout-cap-v${FW_VERSION}.partitions.bin" \
    "boot_app0.bin" \
    "scout-cap-v${FW_VERSION}.app.bin" \
    "scout-cap-v${FW_VERSION}.merged.bin" \
    > manifest.sha256
)

python3 - "${FW_VERSION}" "${CORE_LINE}" "${FQBN}" "${SCRIPT_DIR}" "${RELEASE_DIR}" <<'PY'
import hashlib
import json
import pathlib
import sys

fw_version, core_ver, fqbn, script_dir, release_dir = sys.argv[1:6]
script_path = pathlib.Path(script_dir)
rel_path = pathlib.Path(release_dir)

def sha256_file(p: pathlib.Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()

artifacts = [
    {"name": f"scout-cap-v{fw_version}.bootloader.bin", "offset": "0x2000",  "role": "bootloader"},
    {"name": f"scout-cap-v{fw_version}.partitions.bin", "offset": "0x8000",  "role": "partitions"},
    {"name": "boot_app0.bin",                           "offset": "0xe000",  "role": "otadata"},
    {"name": f"scout-cap-v{fw_version}.app.bin",        "offset": "0x10000", "role": "app"},
    {"name": f"scout-cap-v{fw_version}.merged.bin",     "offset": "0x0",     "role": "merged_factory"},
]
for item in artifacts:
    fp = rel_path / item["name"]
    item["size"] = fp.stat().st_size
    item["sha256"] = sha256_file(fp)

sources = {}
for src_name in ("scout-cap-c5.ino", "Adafruit_NeoPixel.h", "build.sh", "verify_build.py"):
    sp = script_path / src_name
    if sp.exists():
        sources[src_name] = sha256_file(sp)

meta = {
    "brand": "PINGEQUA",
    "product": "Scout Cap",
    "device_id": "scout-cap",
    "hardware": "ESP32-C5HF4-4MB",
    "hw_revision": "V1.7",
    "flash_url": "https://flash.pingequa.com/devices/scout-cap",
    "support_url": "https://www.pingequa.com",
    "version": fw_version,
    "chip": "esp32c5",
    "flash_size": "4MB",
    "flash_mode": "dio",
    "flash_freq": "80m",
    "arduino_esp32_core": core_ver,
    "fqbn": fqbn,
    "upstream_reference": "7h30th3r0n3/Evil-M5Project slave_unified_C5.ino (MIT)",
    "sources_sha256": sources,
    "artifacts": artifacts,
}
(rel_path / "build-info.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
PY

echo "==> Running build & static verification"
python3 "${SCRIPT_DIR}/verify_build.py"
echo "==> Build & verification PASSED: ${RELEASE_DIR}"
