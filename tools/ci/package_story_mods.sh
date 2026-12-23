#!/usr/bin/env bash
# Packs every story mod (examples/story_mods/<id>) as an archive of its own, which the game's Mods screen imports:
#   <out-dir>/<id>-v<the mod's version>.zip  ->  <id>/...
# Checked: valid JSON, "id" is the folder's name, the mod does not ask for a newer engine than the VERSION file,
# and every language of its text has the English keys. Left out: what the map editor keeps for itself and the
# scripts the mod was made with. Reproducible (sorted entries, fixed times).
#
# Usage: tools/ci/package_story_mods.sh <out-dir>
set -euo pipefail

[[ $# -eq 1 ]] || { echo "usage: $0 <out-dir>" >&2; exit 2; }
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
mkdir -p "$1"
OUT="$(cd "$1" && pwd)"
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT

for SRC in "$ROOT"/examples/story_mods/*/; do
    ID="$(basename "$SRC")"
    VERSION="$(python3 -I - "$SRC" "$ROOT/VERSION" <<'PY'
import json, pathlib, sys
src, engine = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2]).read_text().split()[0]
bad = []
docs = {}
for f in sorted(src.rglob("*.json")):
    if any(part.startswith(".") for part in f.relative_to(src).parts):
        continue
    try:
        docs[f.relative_to(src).as_posix()] = json.loads(f.read_text(encoding="utf-8"))
    except (ValueError, UnicodeDecodeError) as e:
        bad.append(f"{f.relative_to(src)}: {e}")
mod = docs.get("mod.json", {})
if mod.get("id") != src.name:
    bad.append(f"mod.json: id {mod.get('id')!r} is not the folder name {src.name!r}")
number = lambda v: tuple(int(n) for n in v.split("."))
if number(mod.get("min_engine_version", "0")) > number(engine):
    bad.append(f"mod.json: needs engine {mod['min_engine_version']}, this is {engine}")
for name, doc in docs.items():
    parts = name.split("/")
    if parts[0] == "text" and parts[1] != "en" and parts[-1] != "lang.json":
        english = docs.get("/".join(["text", "en"] + parts[2:]), {}).get("strings", {})
        if doc.get("strings", {}).keys() != english.keys():
            bad.append(f"{name}: its keys are not the English ones")
if bad:
    sys.exit("\n".join(bad))
print(mod["version"])
PY
)"
    cp -R "$SRC" "$STAGE/$ID"
    find "$STAGE/$ID" -mindepth 1 \( -name '.*' -o -name '__pycache__' -o -name '*.py' \) -prune -exec rm -rf {} +
    find "$STAGE/$ID" -type d -empty -delete
    find "$STAGE/$ID" -exec touch -h -d '2000-01-01 00:00:00 UTC' {} +
    ARCHIVE="$OUT/$ID-v$VERSION.zip"
    rm -f "$ARCHIVE"
    (cd "$STAGE" && find "$ID" -print | LC_ALL=C sort | zip -q -X -D -@ "$ARCHIVE")
    echo "$ARCHIVE"
done
