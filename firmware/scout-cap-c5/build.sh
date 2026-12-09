#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

FW_VERSION="1.0.0"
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
