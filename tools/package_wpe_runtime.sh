#!/usr/bin/env bash
set -euo pipefail

usage() {
  echo "Usage: $0 [--validate-only] RUNTIME_BUNDLE.tar.gz [OUTPUT_DIR] [VERSION]"
  exit 2
}
MODE=package
if [[ "${1:-}" == "--validate-only" ]]; then MODE=validate; shift; fi
[[ $# -ge 1 ]] || usage
ARCHIVE="$(realpath "$1")"
OUT_DIR="${2:-$PWD/wpe-pkg-output}"
VERSION="${3:-03.00}"
[[ -s "$ARCHIVE" ]] || { echo "Missing runtime bundle: $ARCHIVE" >&2; exit 1; }
[[ "$VERSION" =~ ^[0-9]{2}\.[0-9]{2}$ ]] || { echo "Version must be XX.YY" >&2; exit 1; }

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
STAGE="$TMP/stage"
mkdir -p "$STAGE"

# Reject absolute paths, traversal, links, and special files before extracting an
# externally supplied release asset.
python3 - "$ARCHIVE" "$TMP" <<'PY'
import pathlib, sys, tarfile
archive, destination = sys.argv[1:]
with tarfile.open(archive, "r:gz") as tf:
    members = tf.getmembers()
    for member in members:
        name = pathlib.PurePosixPath(member.name)
        if name.is_absolute() or ".." in name.parts:
            raise SystemExit(f"Unsafe archive path: {member.name}")
        if not (member.isfile() or member.isdir()):
            raise SystemExit(f"Unsupported archive entry (links/special files rejected): {member.name}")
    tf.extractall(destination, members=members)
PY

BUNDLE_ROOT="$TMP"
if [[ -d "$TMP/bundle" ]]; then BUNDLE_ROOT="$TMP/bundle"; fi
MANIFEST="$BUNDLE_ROOT/wpe-runtime-manifest.json"
[[ -s "$MANIFEST" ]] || { echo "Bundle must contain wpe-runtime-manifest.json at its root." >&2; exit 1; }
if [[ -d "$BUNDLE_ROOT/stage" ]]; then STAGE="$BUNDLE_ROOT/stage"; fi

python3 - "$MANIFEST" <<'PY'
import json, sys
pinned = "5fd69213bb8f3a7174dc4cef7ed125ca0eff6de9"
with open(sys.argv[1], encoding="utf-8") as f:
    m = json.load(f)
if m.get("schema_version") != 1:
    raise SystemExit("Unsupported WPE runtime manifest schema_version (expected 1)")
if m.get("orbisweb_commit") != pinned:
    raise SystemExit("Runtime bundle is not built from the pinned OrbisWeb revision")
if m.get("webkit_version") != "2.54.2":
    raise SystemExit("Runtime bundle must identify WPE WebKit 2.54.2")
if m.get("smarttube_host_bridge") is not True or m.get("feed_bridge") is not True:
    raise SystemExit("Generic OrbisWeb binaries are not accepted: SmartTube host/feed bridge must be compiled in")
required = {"eboot.bin", "wisp-web.bin", "wisp-web-gpu.bin", "wisp-net.bin"}
if not required.issubset(set(m.get("processes", []))):
    raise SystemExit("Manifest must attest all four PS4 process binaries")
PY

required_bins=(eboot.bin wisp-web.bin wisp-web-gpu.bin wisp-net.bin)
for name in "${required_bins[@]}"; do
  [[ -s "$STAGE/$name" ]] || { echo "Missing PS4 process binary: $name" >&2; exit 1; }
done
[[ -s "$STAGE/wisp/smarttube/index.html" ]] || { echo "Missing staged SmartTube page" >&2; exit 1; }
find "$STAGE/wisp" -maxdepth 1 -type f -name 'icudt*l.dat' -print -quit | grep -q . || { echo "Missing ICU data" >&2; exit 1; }
for asset in wisp/cacert.pem wisp/fonts.conf wisp/ext/api.js fonts/Roboto-Regular.ttf fonts/Roboto-Bold.ttf; do
  [[ -s "$STAGE/$asset" ]] || { echo "Missing runtime asset: $asset" >&2; exit 1; }
done
[[ -s "$STAGE/wisp/fonts/noto/NotoSansCJK-Regular.ttc" ]] || { echo "Missing Noto CJK font" >&2; exit 1; }
compgen -G "$STAGE/wisp/adblock/*.json" >/dev/null || { echo "Missing WebKit extension/adblock data files" >&2; exit 1; }

# Always package the exact UI checked out with this workflow, rather than a stale
# copy embedded in a prebuilt runtime archive.
mkdir -p "$STAGE/wisp/smarttube" "$STAGE/sce_sys" "$STAGE/sce_module"
install -m 0644 "$ROOT/wpe/ui/index.html" "$STAGE/wisp/smarttube/index.html"
install -m 0644 "$ROOT/sce_sys/icon0.png" "$STAGE/sce_sys/icon0.png"

if [[ "$MODE" == validate ]]; then
  echo "WPE runtime bundle structure and SmartTube host-bridge manifest validated (no PS4 package built)."
  exit 0
fi

: "${OO_PS4_TOOLCHAIN:?OO_PS4_TOOLCHAIN must be set by the OpenOrbis toolchain image}"
PKGTOOL="$OO_PS4_TOOLCHAIN/bin/linux/PkgTool.Core"
[[ -x "$PKGTOOL" ]] || { echo "PkgTool.Core not found at $PKGTOOL" >&2; exit 1; }

# Add the standard OpenOrbis PS4 runtime modules, while preserving any
# bundle-specific PRX files. These are required by the PS4 package layout.
module_dirs=(
  "$OO_PS4_TOOLCHAIN/samples/piglet/sce_module"
  "$OO_PS4_TOOLCHAIN/samples/hello_world/sce_module"
  "$OO_PS4_TOOLCHAIN/bin/data/modules"
  "$OO_PS4_TOOLCHAIN/src/modules"
)
for module_dir in "${module_dirs[@]}"; do
  [[ -d "$module_dir" ]] || continue
  while IFS= read -r -d '' module; do
    target="$STAGE/sce_module/$(basename "$module")"
    [[ -s "$target" ]] || install -m 0644 "$module" "$target"
  done < <(find "$module_dir" -maxdepth 1 -type f -name '*.prx' -print0)
done
for module in libc.prx libSceFios2.prx; do
  [[ -s "$STAGE/sce_module/$module" ]] || { echo "Required OpenOrbis module missing: $module" >&2; exit 1; }
done
prx_count="$(find "$STAGE/sce_module" -maxdepth 1 -type f -name '*.prx' | wc -l)"
(( prx_count >= 2 )) || { echo "Expected at least two PRX modules; found $prx_count" >&2; exit 1; }

stage_mb=$(( $(du -sb "$STAGE" | cut -f1) / 1048576 ))
(( stage_mb <= 3500 )) || { echo "Stage is $stage_mb MiB; PkgTool.Core limit is approximately 4 GiB." >&2; exit 1; }

TITLE_ID="STBP00001"
CONTENT_ID="IV0000-STBP00001_00-SMARTTUBEPS43000"
SFO="$STAGE/sce_sys/param.sfo"
"$PKGTOOL" sfo_new "$SFO"
set_entry() { "$PKGTOOL" sfo_setentry "$SFO" "$1" --type "$2" --maxsize "$3" --value "$4" >/dev/null; }
set_entry APP_TYPE Integer 4 1
set_entry APP_VER Utf8 8 "$VERSION"
set_entry ATTRIBUTE Integer 4 2
set_entry CATEGORY Utf8 4 gd
set_entry CONTENT_ID Utf8 48 "$CONTENT_ID"
set_entry DOWNLOAD_DATA_SIZE Integer 4 0
set_entry SYSTEM_VER Integer 4 0
set_entry TITLE Utf8 128 "SmartTube PS4"
set_entry TITLE_ID Utf8 12 "$TITLE_ID"
set_entry VERSION Utf8 8 "$VERSION"

# Build a complete GP4 manifest from the staged runtime tree. Every file is
# enumerated; empty directories are omitted because PkgTool rejects them.
python3 - "$STAGE" "$CONTENT_ID" <<'PY'
import os, sys, xml.etree.ElementTree as ET
stage, content_id = sys.argv[1:]
root = ET.Element("psproject", {"fmt":"gp4", "version":"1000",
    "xmlns:xsd":"http://www.w3.org/2001/XMLSchema",
    "xmlns:xsi":"http://www.w3.org/2001/XMLSchema-instance"})
volume = ET.SubElement(root, "volume")
ET.SubElement(volume, "volume_type").text = "pkg_ps4_app"
ET.SubElement(volume, "volume_id").text = "PS4VOLUME"
ET.SubElement(volume, "volume_ts").text = "2026-12-06 00:00:00"
ET.SubElement(volume, "package", {"content_id":content_id,
    "passcode":"00000000000000000000000000000000",
    "storage_type":"digital50", "app_type":"full"})
chunk = ET.SubElement(volume, "chunk_info", {"chunk_count":"1","scenario_count":"1"})
chunks = ET.SubElement(chunk, "chunks")
ET.SubElement(chunks, "chunk", {"id":"0","layer_no":"0","label":"Chunk #0"})
scenarios = ET.SubElement(chunk, "scenarios", {"default_id":"0"})
ET.SubElement(scenarios, "scenario", {"id":"0","type":"sp",
    "initial_chunk_count":"1","label":"Scenario #0"}).text = "0"
files = ET.SubElement(root, "files", {"img_no":"0"})
all_files = []
for base, dirs, names in os.walk(stage):
    dirs.sort()
    for name in sorted(names):
        full = os.path.join(base, name)
        if os.path.isfile(full):
            rel = os.path.relpath(full, stage).replace(os.sep, "/")
            all_files.append(rel)
for rel in sorted(all_files):
    ET.SubElement(files, "file", {"targ_path":rel, "orig_path":rel})
rootdir = ET.SubElement(root, "rootdir")
for name in sorted(os.listdir(stage)):
    path = os.path.join(stage, name)
    if os.path.isdir(path) and any(os.scandir(path)):
        ET.SubElement(rootdir, "dir", {"targ_name":name})
ET.indent(root, space="  ")
ET.ElementTree(root).write(os.path.join(stage, "pkg.gp4"), encoding="utf-8", xml_declaration=True)
PY

mkdir -p "$OUT_DIR"
OUT_DIR="$(realpath "$OUT_DIR")"
(
  cd "$STAGE"
  DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 "$PKGTOOL" pkg_build pkg.gp4 "$OUT_DIR"
)
shopt -s nullglob
packages=("$OUT_DIR"/*.pkg)
(( ${#packages[@]} == 1 )) || { echo "Expected exactly one output PKG; found ${#packages[@]}" >&2; exit 1; }
PKG="${packages[0]}"
[[ -s "$PKG" ]] || { echo "PKG output is empty" >&2; exit 1; }
cp "$MANIFEST" "$OUT_DIR/wpe-runtime-manifest.json"
sha256sum "$PKG" | tee "$OUT_DIR/$(basename "$PKG").sha256"
file "$PKG"
echo "WPE PS4 package created: $PKG"
