#!/usr/bin/env python3
"""
Exporta lotes compactos de personagens de config/knowledge/characters.json
para preparo do Passo 3A.4 (skills_parsed.json).

Uso:
    python tools/export_skills_batch.py
    python tools/export_skills_batch.py --batch-size 10 --out-dir scratch/skills_batches
    python tools/export_skills_batch.py --ids 1161,1160,1147
    python tools/export_skills_batch.py --all
"""

from __future__ import annotations

import argparse
import json
import re
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
CHARACTERS_PATH = ROOT / "config" / "knowledge" / "characters.json"
ROSTER_PATH = ROOT / "config" / "knowledge" / "roster.json"

KEEP_FIELDS = (
    "id",
    "name",
    "tier_rank",
    "organization",
    "faction_tags",
    "tactic_role",
    "attribute",
    "weak_range",
    "active_skills",
    "passives",
    "gift_upgrades",
    "skill_up_effects",
    "star_talent",
    "exclusive_equipment",
    "effect_definitions",
)

JSONC_RE = re.compile(r'"(?:\\.|[^"\\])*"|//[^\n]*')


def load_jsonc(path: Path) -> Any:
    text = path.read_text(encoding="utf-8")
    cleaned = JSONC_RE.sub(lambda m: m.group(0) if m.group(0).startswith('"') else "", text)
    return json.loads(cleaned)


def collect_account_ids(roster: dict[str, Any]) -> list[str]:
    seen: set[str] = set()
    ordered: list[str] = []

    def add(uid: Any) -> None:
        if uid is None:
            return
        s = str(uid)
        if s not in seen:
            seen.add(s)
            ordered.append(s)

    for team in roster.get("teams", []):
        for unit in team.get("main_lineup", []):
            add(unit.get("id"))
        reinf = team.get("reinforcement")
        if isinstance(reinf, dict):
            add(reinf.get("id"))

    for unit in roster.get("owned_lv350_units", []):
        add(unit.get("id"))

    for unit in roster.get("owned_notable_lv300_units", []):
        add(unit.get("id"))

    return ordered


def index_characters(chars_raw: Any) -> dict[str, dict[str, Any]]:
    if isinstance(chars_raw, list):
        items = chars_raw
    elif isinstance(chars_raw, dict) and "characters" in chars_raw:
        c_val = chars_raw["characters"]
        items = c_val if isinstance(c_val, list) else list(c_val.values())
    elif isinstance(chars_raw, dict):
        items = list(chars_raw.values())
    else:
        raise ValueError("Formato inesperado em characters.json")

    return {str(c["id"]): c for c in items if isinstance(c, dict) and "id" in c}


def trim_character(char: dict[str, Any]) -> dict[str, Any]:
    return {k: char[k] for k in KEEP_FIELDS if k in char}


def main() -> None:
    parser = argparse.ArgumentParser(description="Exporta lotes compactos de skills de characters.json")
    parser.add_argument("--ids", type=str, default="", help="Lista de IDs separados por vírgula (ex: 1161,1160)")
    parser.add_argument("--all", action="store_true", help="Exportar todos os personagens de characters.json")
    parser.add_argument("--batch-size", type=int, default=10, help="Tamanho de cada lote (padrão: 10)")
    parser.add_argument("--out-dir", type=str, default="scratch/skills_batches", help="Diretório de saída")
    args = parser.parse_args()

    chars_map = index_characters(load_jsonc(CHARACTERS_PATH))

    if args.all:
        target_ids = sorted(chars_map.keys())
    elif args.ids.strip():
        target_ids = [x.strip() for x in args.ids.split(",") if x.strip()]
    else:
        roster = load_jsonc(ROSTER_PATH)
        target_ids = collect_account_ids(roster)

    missing = [uid for uid in target_ids if uid not in chars_map]
    if missing:
        print(f"AVISO: {len(missing)} IDs não encontrados em characters.json: {missing}")

    selected = [trim_character(chars_map[uid]) for uid in target_ids if uid in chars_map]

    out_dir = Path(args.out_dir)
    if not out_dir.is_absolute():
        out_dir = ROOT / out_dir
    out_dir.mkdir(parents=True, exist_ok=True)

    # Limpar lotes anteriores para evitar sobras
    for old in out_dir.glob("batch_*.json"):
        old.unlink()

    batch_size = max(1, args.batch_size)
    batches = [selected[i : i + batch_size] for i in range(0, len(selected), batch_size)]

    for idx, batch in enumerate(batches, start=1):
        out_file = out_dir / f"batch_{idx:02d}.json"
        payload = {
            "batch_index": idx,
            "total_batches": len(batches),
            "count": len(batch),
            "ids": [str(c["id"]) for c in batch],
            "characters": batch,
        }
        out_file.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    print(f"Exportados {len(selected)} personagens em {len(batches)} lotes para {out_dir}")


if __name__ == "__main__":
    main()
