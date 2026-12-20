#!/usr/bin/env python3
"""Brings the RetroAchievements set of Silent Hill (retroachievements.org, game 11252) into gamedata/.

The engine's achievements are its own (no network, no account): gamedata/achievements/<Name>.json say what each one
is called, how many points it is worth and which badge it shows, gamedata/text/en/achievements.json holds the
English title and description, gamedata/achievements/badges/<Name>.png the badge, and gamedata/scripts/achievements.lua
what earns it. This tool reads the set as RetroAchievements publishes it and writes the first three; the rules stay
the project's own.

  import_ra_set.py <source> [--badges <dir>] [--root <repo>] [--write] [--all]

<source> is either the answer of the web API's API_GetGameExtended.php for game 11252 (JSON, saved by whoever has an
API key) or the game's page https://retroachievements.org/game/11252 saved from a browser (HTML: the page carries its
data as JSON in the data-page attribute). <dir> holds the badges as the site serves them, Badge/<BadgeName>.png
(media.retroachievements.org/Badge/<BadgeName>.png); every picture is decoded with Pillow before it is used and saved
again as a clean PNG.

An achievement's name is its title in PascalCase ("Who's Afraid of a Reptile?" -> WhosAfraidOfAReptile). Without
--write the tool only reports what it would change. Achievements of the set that no rule earns yet are left out unless
--all is given (they would be shown but could never be earned). English text that changes is listed: the other
languages' gamedata/text/<lang>/achievements.json need those keys translated again.

Run it with python3 -I; the downloaded files are only read.
"""

from __future__ import annotations

import argparse
import html
import io
import json
import re
import sys
from pathlib import Path

SET_URL = "retroachievements.org, game 11252"
CORE_FLAGS = 3  # the API's Flags of an achievement of the core set (5: unofficial)
# Names that are not the title in PascalCase, by the achievement's id on the site.
NAMES = {86026: "FaFaFaBetter"}  # "Fa-fa-fa-fa, Fa-fa-fa-fa-fa, Fa, Better"


def pascal_name(title: str) -> str:
    words = re.findall(r"[A-Za-z0-9]+", title.replace("'", ""))
    name = "".join(w[:1].upper() + w[1:] for w in words)
    if not name or name[0].isdigit():
        name = "A" + name
    return name


def lower_keys(d: dict) -> dict:
    return {str(k).lower(): v for k, v in d.items()}


def looks_like_achievement(d: dict) -> bool:
    k = lower_keys(d)
    return "title" in k and "description" in k and "points" in k and ("id" in k or "badgename" in k)


def find_achievements(node, out: list) -> None:
    """Every object that looks like an achievement, wherever the document keeps them (a list, or a map by id)."""
    if isinstance(node, dict):
        if looks_like_achievement(node):
            out.append(lower_keys(node))
            return
        for v in node.values():
            find_achievements(v, out)
    elif isinstance(node, list):
        for v in node:
            find_achievements(v, out)


def read_source(path: Path) -> list[dict]:
    text = path.read_text(encoding="utf-8", errors="replace")
    stripped = text.lstrip()
    if stripped.startswith("{") or stripped.startswith("["):
        doc = json.loads(text)
    else:
        # The page's data: a <script data-page="app" type="application/json"> element, or (older pages) the
        # data-page attribute of the app's element itself.
        m = re.search(r'<script[^>]*\bdata-page="app"[^>]*>(.*?)</script>', text, re.S)
        if m:
            doc = json.loads(m.group(1))
        else:
            m = re.search(r'data-page="(\{[^"]*)"', text) or re.search(r"data-page='(\{[^']*)'", text)
            if not m:
                raise SystemExit(f"{path}: no data-page data (save the whole page, not a challenge page)")
            doc = json.loads(html.unescape(m.group(1)))
    found: list[dict] = []
    find_achievements(doc, found)
    by_id: dict[int, dict] = {}
    for a in found:
        flags = a.get("flags")
        if flags is not None and int(flags) != CORE_FLAGS:
            continue
        ident = int(a.get("id", 0) or 0)
        by_id.setdefault(ident, a)
    result = []
    for a in by_id.values():
        badge = str(a.get("badgename") or "")
        if not badge:
            url = str(a.get("badgeunlockedurl") or a.get("badgeurl") or "")
            m = re.search(r"/Badge/([0-9A-Za-z]+?)(?:_lock)?\.png", url)
            badge = m.group(1) if m else ""
        result.append({
            "id": int(a.get("id", 0) or 0),
            "title": str(a["title"]).strip(),
            "text": str(a["description"]).strip(),
            "points": int(a["points"]),
            "badge": badge,
            "order": int(a.get("displayorder", a.get("ordercolumn", 0)) or 0),
        })
    result.sort(key=lambda a: (a["order"], a["id"]))
    return result


def rules_names(root: Path) -> set[str]:
    lua = (root / "gamedata/scripts/achievements.lua").read_text(encoding="utf-8")
    return set(re.findall(r'"([A-Z][A-Za-z0-9]+)"', lua))


def clean_badge(src: Path) -> bytes:
    from PIL import Image  # only when badges are imported

    with Image.open(src) as im:
        im.load()
        if im.width < 16 or im.height < 16 or im.width > 512 or im.height > 512:
            raise ValueError(f"{src}: {im.width}x{im.height} is not a badge")
        out = io.BytesIO()
        im.convert("RGBA").save(out, format="PNG", optimize=True)
        return out.getvalue()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("source", type=Path)
    ap.add_argument("--badges", type=Path, help="folder with Badge/<BadgeName>.png or <BadgeName>.png")
    ap.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--all", action="store_true", help="also the achievements no rule earns yet")
    args = ap.parse_args()

    root = args.root
    data_dir = root / "gamedata/achievements"
    badge_dir = data_dir / "badges"
    text_file = root / "gamedata/text/en/achievements.json"
    text = json.loads(text_file.read_text(encoding="utf-8"))
    strings: dict = text["strings"]
    rules = rules_names(root)

    entries = read_source(args.source)
    if not entries:
        print(f"{args.source}: no achievements found", file=sys.stderr)
        return 1
    print(f"{len(entries)} achievements in the set, {sum(e['points'] for e in entries)} points")

    changed_text: list[str] = []
    grey_badges: list[str] = []
    seen: set[str] = set()
    for order, e in enumerate(entries, 1):
        name = NAMES.get(e["id"]) or pascal_name(e["title"])
        seen.add(name)
        file = data_dir / f"{name}.json"
        if name not in rules and not file.exists() and not args.all:
            print(f"  skipped {name} (#{e['id']}): no rule in gamedata/scripts/achievements.lua yet")
            continue
        doc = json.loads(file.read_text(encoding="utf-8")) if file.exists() else {
            "description": f"Earned as gamedata/scripts/achievements.lua says. From the RetroAchievements set of "
                           f"Silent Hill, {SET_URL}."}
        doc["points"] = e["points"]
        doc["order"] = (e["order"] or order) * 10
        doc["retroachievements_id"] = e["id"]
        for part, value in (("title", e["title"]), ("text", e["text"])):
            key = f"achievements.{name}.{part}"
            if strings.get(key) != value:
                changed_text.append(key)
                strings[key] = value
        picture = None
        if args.badges and e["badge"]:
            # A page saved from a browser keeps the pictures it showed: the grey <badge>_lock.png of an achievement
            # the person who saved it has not earned. The colour one is taken when it is there.
            stem = e["badge"]
            for candidate in (args.badges / "Badge" / f"{stem}.png", args.badges / f"{stem}.png",
                              args.badges / "Badge" / f"{stem}_lock.png", args.badges / f"{stem}_lock.png"):
                if candidate.is_file():
                    picture = clean_badge(candidate)
                    if candidate.stem.endswith("_lock"):
                        grey_badges.append(name)
                    break
            if picture is None:
                print(f"  {name}: badge {stem}.png not found")
        print(f"  {name}: {e['points']} points{'' if name in rules else ' (no rule yet)'}")
        if args.write:
            file.write_text(json.dumps(doc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
            if picture is not None:
                badge_dir.mkdir(parents=True, exist_ok=True)
                (badge_dir / f"{name}.png").write_bytes(picture)

    for file in sorted(data_dir.glob("*.json")):
        if file.stem not in seen:
            print(f"  {file.stem}: in gamedata but not in the set (a title that changed?)")
    if args.write:
        text_file.write_text(json.dumps(text, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    if grey_badges:
        print(f"{len(grey_badges)} badges only in grey (_lock): save the page again with them earned, or the "
              "pictures of media.retroachievements.org/Badge/<badge>.png")
    if changed_text:
        print("English text that changed (translate again in every language):")
        for key in changed_text:
            print("  " + key)
    if not args.write:
        print("(nothing written: --write)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
