#!/usr/bin/env python3
"""
Gera config/knowledge/special_cells.json a partir dos JSONs estáticos de
https://btc-web-863ee.web.app (Special Cells / EX+100, rarity == 6).

Uso:
    python tools/fetch_special_cells.py
"""

from __future__ import annotations

import json
import re
import urllib.request
from pathlib import Path
from typing import Any

BASE_URL = "https://btc-web-863ee.web.app"
OUT_PATH = Path(__file__).resolve().parent.parent / "config" / "knowledge" / "special_cells.json"

TAG_RE = re.compile(r"</?color[^>]*>", re.IGNORECASE)


def fetch_json(path: str) -> Any:
    req = urllib.request.Request(BASE_URL + path, headers={"User-Agent": "Mozilla/5.0"})
    with urllib.request.urlopen(req, timeout=30) as resp:
        return json.loads(resp.read().decode("utf-8"))


def clean_text(text: str | None) -> str:
    if not text:
        return ""
    return TAG_RE.sub("", text).strip()


def build_lang_map(rows: list[dict[str, Any]]) -> dict[str, str]:
    out: dict[str, str] = {}
    for row in rows:
        data = row.get("data") or {}
        key = data.get("id") or row.get("row_key")
        if key:
            out[key] = clean_text(data.get("content", ""))
    return out


def parse_main_attr(raw: str | None) -> list[str]:
    if not raw:
        return []
    try:
        parsed = json.loads(raw)
        if isinstance(parsed, dict):
            return [v.get("type", "") for v in parsed.values() if isinstance(v, dict) and v.get("type")]
    except json.JSONDecodeError:
        pass
    return []


def resolve_effect_list(
    effect_ids: list[str],
    effects_map: dict[str, dict[str, Any]],
    attr_map: dict[str, dict[str, Any]],
) -> list[dict[str, Any]]:
    resolved: list[dict[str, Any]] = []
    for eid in effect_ids:
        eff = effects_map.get(eid)
        if not eff:
            continue
        attr_key = eff.get("attr_effect")
        attr = attr_map.get(attr_key) if attr_key else None
        if attr:
            raw_val = attr.get("value")
            try:
                parsed_val = json.loads(raw_val) if isinstance(raw_val, str) else raw_val
            except json.JSONDecodeError:
                parsed_val = raw_val
            resolved.append(
                {
                    "effect_id": eid,
                    "attr_type": attr.get("attr_type", []),
                    "grow_type": attr.get("grow_type", ""),
                    "target": attr.get("target", ""),
                    "value": parsed_val,
                }
            )
        else:
            # Efeito não-numérico ou mecânico (ex: buff/debuff/trigger)
            entry: dict[str, Any] = {"effect_id": eid}
            for k in ("effect_type", "target", "trigger_type", "param"):
                if k in eff and eff[k] not in (None, "", []):
                    entry[k] = eff[k]
            resolved.append(entry)
    return resolved


def resolve_skill(
    skill_id: str | None,
    skills_map: dict[str, dict[str, Any]],
    effects_map: dict[str, dict[str, Any]],
    attr_map: dict[str, dict[str, Any]],
    lang_en: dict[str, str],
    lang_pt: dict[str, str],
) -> dict[str, Any] | None:
    if not skill_id:
        return None
    sk = skills_map.get(skill_id)
    if not sk:
        return None
    name_tid = sk.get("name", "")
    desc_tid = sk.get("desc_short") or sk.get("max_desc_short") or ""
    return {
        "id": skill_id,
        "name_en": lang_en.get(name_tid, ""),
        "name_pt": lang_pt.get(name_tid, ""),
        "desc_en": lang_en.get(desc_tid, ""),
        "desc_pt": lang_pt.get(desc_tid, ""),
        "effects": resolve_effect_list(sk.get("effects") or [], effects_map, attr_map),
    }


def main() -> None:
    print("Baixando dados de btc-web-863ee.web.app...")
    equip_rows = fetch_json("/hero-data/Equip.json")
    skills_rows = fetch_json("/hero-data/FightingSkill.json")
    effects_rows = fetch_json("/hero-data/Effect.json")
    attr_rows = fetch_json("/hero-data/AttrEffect.json")
    lang_en = build_lang_map(fetch_json("/lang/TranslateForMultiEN.json"))
    lang_pt = build_lang_map(fetch_json("/lang/TranslateForMultiPT.json"))

    skills_map = {r["row_key"]: r["data"] for r in skills_rows if "data" in r}
    effects_map = {r["row_key"]: r["data"] for r in effects_rows if "data" in r}
    attr_map = {r["row_key"]: r["data"] for r in attr_rows if "data" in r}

    cells: list[dict[str, Any]] = []
    for row in equip_rows:
        d = row.get("data") or {}
        if d.get("rarity") != 6:
            continue

        name_tid = d.get("name", "")
        hero_id = str(d["hero"]) if d.get("hero") is not None else None

        cell = {
            "id": d["id"],
            "hero_id": hero_id,
            "slot_type": d.get("type", ""),
            "rc_type": d.get("rctype", ""),
            "rarity": d.get("rarity", 6),
            "icon": d.get("icon", ""),
            "name_en": lang_en.get(name_tid, ""),
            "name_pt": lang_pt.get(name_tid, ""),
            "main_attr_types": parse_main_attr(d.get("main_attr")),
            "unique_skill": resolve_skill(
                d.get("unique_skill"), skills_map, effects_map, attr_map, lang_en, lang_pt
            ),
            "rc_type_skill": resolve_skill(
                d.get("rctypeskill"), skills_map, effects_map, attr_map, lang_en, lang_pt
            ),
        }
        cells.append(cell)

    cells.sort(key=lambda c: (c["hero_id"] or "", c["slot_type"], c["id"]))

    payload = {
        "schema_version": 1,
        "source": f"{BASE_URL}/cells",
        "count": len(cells),
        "special_cells": cells,
    }

    OUT_PATH.parent.mkdir(parents=True, exist_ok=True)
    OUT_PATH.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"Gerado {OUT_PATH} com {len(cells)} Special Cells.")


if __name__ == "__main__":
    main()
