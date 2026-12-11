#!/usr/bin/env python3
"""
Consolida e audita lotes de skills parseadas em scratch/skills_parsed_raw/*.json
para gerar config/knowledge/skills_parsed.json (schema_version: 1).

Uso:
    python tools/merge_skills_parsed.py
    python tools/merge_skills_parsed.py --in-dir scratch/skills_parsed_raw --out config/knowledge/skills_parsed.json
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
CHARACTERS_PATH = ROOT / "config" / "knowledge" / "characters.json"
DEFAULT_IN_DIR = ROOT / "scratch" / "skills_parsed_raw"
DEFAULT_OUT_PATH = ROOT / "config" / "knowledge" / "skills_parsed.json"

JSONC_RE = re.compile(r'"(?:\\.|[^"\\])*"|//[^\n]*')
BACKUP_RE = re.compile(r"\bback-?up\b", re.IGNORECASE)


def load_jsonc(path: Path) -> Any:
    text = path.read_text(encoding="utf-8")
    cleaned = JSONC_RE.sub(lambda m: m.group(0) if m.group(0).startswith('"') else "", text)
    return json.loads(cleaned)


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


def extract_batch_characters(raw: Any) -> list[dict[str, Any]]:
    if isinstance(raw, list):
        return [x for x in raw if isinstance(x, dict)]
    if isinstance(raw, dict):
        if isinstance(raw.get("characters"), list):
            return [x for x in raw["characters"] if isinstance(x, dict)]
        if "id" in raw:
            return [raw]
    raise ValueError("Lote JSON deve ser uma lista de personagens ou um objeto com chave 'characters'.")


def has_works_in_backup_true(obj: Any) -> bool:
    if isinstance(obj, dict):
        if obj.get("works_in_backup") is True:
            return True
        return any(has_works_in_backup_true(v) for v in obj.values())
    if isinstance(obj, list):
        return any(has_works_in_backup_true(v) for v in obj)
    return False


def collect_unmodeled_clauses(obj: Any, out: list[str]) -> None:
    if isinstance(obj, dict):
        for k, v in obj.items():
            if k == "unmodeled_clauses" and isinstance(v, list):
                for item in v:
                    if isinstance(item, str) and item.strip():
                        out.append(item.strip())
                    elif item is not None:
                        out.append(json.dumps(item, ensure_ascii=False))
            else:
                collect_unmodeled_clauses(v, out)
    elif isinstance(obj, list):
        for item in obj:
            collect_unmodeled_clauses(item, out)


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Consolida e audita lotes em scratch/skills_parsed_raw/*.json para config/knowledge/skills_parsed.json"
    )
    parser.add_argument(
        "--in-dir",
        type=str,
        default=str(DEFAULT_IN_DIR),
        help="Diretório contendo os lotes *.json (padrão: scratch/skills_parsed_raw)",
    )
    parser.add_argument(
        "--out",
        type=str,
        default=str(DEFAULT_OUT_PATH),
        help="Caminho do arquivo consolidado de saída (padrão: config/knowledge/skills_parsed.json)",
    )
    args = parser.parse_args()

    in_dir = Path(args.in_dir)
    if not in_dir.is_absolute():
        in_dir = ROOT / in_dir

    out_path = Path(args.out)
    if not out_path.is_absolute():
        out_path = ROOT / out_path

    if not in_dir.exists():
        print(f"[ERROR] Diretório de entrada não existe: {in_dir}", file=sys.stderr)
        sys.exit(1)

    batch_files = sorted(in_dir.glob("*.json"))
    if not batch_files:
        print(f"[ERROR] Nenhum arquivo *.json encontrado em: {in_dir}", file=sys.stderr)
        sys.exit(1)

    chars_ref = index_characters(load_jsonc(CHARACTERS_PATH))

    errors: list[str] = []
    warnings: list[str] = []
    unmodeled_by_char: dict[str, list[str]] = {}
    seen_ids: dict[str, str] = {}
    merged: list[dict[str, Any]] = []

    for bf in batch_files:
        try:
            raw = load_jsonc(bf)
            entries = extract_batch_characters(raw)
        except Exception as exc:
            errors.append(f"{bf.name}: falha ao ler/parsear lote ({exc})")
            continue

        for entry in entries:
            cid = str(entry.get("id", "")).strip()
            ctx = f"{bf.name} [id={cid or '<vazio>'}]"

            # 1. ID único, existente em characters.json e name coerente
            if not cid:
                errors.append(f"{ctx}: campo 'id' ausente ou vazio.")
                continue
            if cid in seen_ids:
                errors.append(f"{ctx}: ID duplicado (já visto em {seen_ids[cid]}).")
                continue
            seen_ids[cid] = bf.name

            ref = chars_ref.get(cid)
            if ref is None:
                errors.append(f"{ctx}: ID não existe em characters.json.")
                continue

            ref_name = str(ref.get("name", "")).strip()
            entry_name = str(entry.get("name", "")).strip()
            if entry_name != ref_name:
                errors.append(f"{ctx}: 'name' divergente (lote='{entry_name}' vs characters.json='{ref_name}').")

            # 2. active_skill.ranks com 3 ranks (stars 1, 2, 3) e multiplier_min_pct <= multiplier_max_pct
            active = entry.get("active_skill")
            if not isinstance(active, dict) or not isinstance(active.get("ranks"), list):
                errors.append(f"{ctx}: 'active_skill.ranks' ausente ou inválido.")
            else:
                ranks = active["ranks"]
                stars_list = [r.get("stars") for r in ranks if isinstance(r, dict)]
                if len(ranks) != 3 or sorted(stars_list) != [1, 2, 3]:
                    errors.append(f"{ctx}: 'active_skill.ranks' deve ter 3 ranks com stars [1, 2, 3] (encontrado: {stars_list}).")
                for r in ranks:
                    if not isinstance(r, dict):
                        errors.append(f"{ctx}: rank não é objeto em active_skill.ranks.")
                        continue
                    r_star = r.get("stars")
                    mn = r.get("multiplier_min_pct")
                    mx = r.get("multiplier_max_pct")
                    if mn is None or mx is None:
                        errors.append(f"{ctx} (rank {r_star}): multiplier_min_pct/multiplier_max_pct ausente.")
                    elif mn > mx:
                        errors.append(f"{ctx} (rank {r_star}): multiplier_min_pct ({mn}) > multiplier_max_pct ({mx}).")

            # 3. Auditoria anti-bug Ultra- em effect_definitions -> named_effects
            ref_eff_defs = ref.get("effect_definitions")
            if isinstance(ref_eff_defs, dict) and ref_eff_defs:
                named_effects = entry.get("named_effects")
                if not isinstance(named_effects, list):
                    errors.append(f"{ctx}: 'named_effects' ausente, mas characters.json possui {len(ref_eff_defs)} effect_definitions.")
                else:
                    by_orig_key: dict[str, dict[str, Any]] = {}
                    for ne in named_effects:
                        if isinstance(ne, dict) and isinstance(ne.get("original_key"), str):
                            by_orig_key[ne["original_key"]] = ne

                    for orig_key in ref_eff_defs.keys():
                        ne = by_orig_key.get(orig_key)
                        if ne is None:
                            errors.append(f"{ctx}: effect_definition '{orig_key}' não preservada em named_effects[].original_key.")
                        elif orig_key.startswith("Ultra-"):
                            ne_id = str(ne.get("id", ""))
                            if not ne_id.startswith("ultra_"):
                                errors.append(
                                    f"{ctx}: chave '{orig_key}' (Ultra-) perdeu prefixo 'ultra_' em named_effects[].id ('{ne_id}')."
                                )

            # 4. Auditoria works_in_backup
            raw_ref_text = json.dumps(ref, ensure_ascii=False)
            if BACKUP_RE.search(raw_ref_text) and not has_works_in_backup_true(entry):
                warnings.append(
                    f"[WARN] {ctx} ({ref_name}): texto bruto menciona 'back-up/backup', mas nenhuma entrada tem works_in_backup=true."
                )

            # 5. Coleta de unmodeled_clauses
            clauses: list[str] = []
            collect_unmodeled_clauses(entry, clauses)
            if clauses:
                unmodeled_by_char[f"{cid} ({ref_name})"] = clauses

            merged.append(entry)

    # Relatório
    for w in warnings:
        print(w)

    total_unmodeled = sum(len(v) for v in unmodeled_by_char.values())
    print(f"\nResumo unmodeled_clauses: {total_unmodeled} cláusula(s) em {len(unmodeled_by_char)} personagem(ns).")
    for char_label, clauses in unmodeled_by_char.items():
        print(f"  - {char_label}: {len(clauses)}")
        for cl in clauses[:5]:
            print(f"      * {cl}")
        if len(clauses) > 5:
            print(f"      * ... (+{len(clauses) - 5} outras)")

    if errors:
        print(f"\n[FAIL] {len(errors)} erro(s) crítico(s) encontrado(s). Arquivo final NÃO foi sobrescrito:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        sys.exit(1)

    merged.sort(key=lambda c: str(c.get("id", "")))
    payload = {
        "schema_version": 1,
        "count": len(merged),
        "characters": merged,
    }

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(
        f"\n[OK] Gerado {out_path} com {len(merged)} personagem(ns) "
        f"(lotes={len(batch_files)}, avisos={len(warnings)}, unmodeled_clauses={total_unmodeled})."
    )


if __name__ == "__main__":
    main()
