#!/usr/bin/env python3
"""Suíte de testes de regressão offline do tg-btc-bot."""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXE_PATH = ROOT / "build" / "Release" / "tgbot.exe"
TESTS_EXE_PATH = ROOT / "build" / "Release" / "tgbot_tests.exe"
CASES_PATH = ROOT / "tests" / "cases.json"
LAST_RUN_AUDIT_PATH = ROOT / "debug" / "last_run" / "run_audit.json"


def run_cmd(args: list[str]) -> tuple[int, str]:
    proc = subprocess.run(
        [str(EXE_PATH), *args],
        cwd=str(ROOT),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    return proc.returncode, proc.stdout + proc.stderr


def check_unit_tests() -> tuple[bool, str]:
    if not TESTS_EXE_PATH.exists():
        return False, f"executavel ausente: {TESTS_EXE_PATH}"
    proc = subprocess.run(
        [str(TESTS_EXE_PATH)],
        cwd=str(ROOT),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if proc.returncode != 0:
        return False, f"exit={proc.returncode} | {(proc.stdout + proc.stderr).strip()}"
    return True, "ok"


def check_combat_memory_tests() -> tuple[bool, str]:
    proc = subprocess.run(
        [sys.executable, "-m", "unittest", "tests/test_combat_memory.py"],
        cwd=str(ROOT),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if proc.returncode != 0:
        return False, f"exit={proc.returncode} | {(proc.stdout + proc.stderr).strip()}"
    return True, "ok"


def check_simulate_battle_json() -> tuple[bool, str]:
    img = ROOT / "debug" / "tela(385).png"
    if not img.exists():
        return True, "skip (tela(385).png ausente)"
    code, out = run_cmd([
        "--simulate-battle", str(img), "--team", "2", "--rollouts", "40", "--json"
    ])
    if code != 0:
        return False, f"exit={code}"
    try:
        data = json.loads(out)
    except Exception as exc:
        return False, f"JSON invalido: {exc}"
    if data.get("mode_id") != "provacao_infinita":
        return False, f"mode_id inesperado: {data.get('mode_id')}"
    if len(data.get("actions") or []) < 1:
        return False, "actions vazio"
    mc = data.get("monte_carlo") or {}
    wr = mc.get("win_rate", -1.0)
    if mc.get("rollouts") != 40 or not (0.0 <= wr <= 1.0):
        return False, f"monte_carlo invalido: {mc}"
    return True, "ok"


def check_suggest_team_json() -> tuple[bool, str]:
    code, out = run_cmd([
        "--suggest-team", "--mode", "arena_atributo_hab",
        "--enemies", "speed,speed,strength,wit", "--rollouts", "40", "--json"
    ])
    if code != 0:
        return False, f"exit={code}"
    try:
        data = json.loads(out)
    except Exception as exc:
        return False, f"JSON invalido: {exc}"
    if data.get("pool_size", 0) <= 0:
        return False, "pool_size <= 0"
    recs = data.get("recommendations") or []
    if len(recs) < 1:
        return False, "recommendations vazio"
    flex_attrs = {"psyche", "wit", "dst"}
    for rec in recs:
        units = list(rec.get("main_characters") or [])
        if rec.get("reinforcement"):
            units.append(rec["reinforcement"])
        flex_cnt = 0
        for u in units:
            attr = u.get("attribute")
            if attr != "skill" and attr not in flex_attrs:
                return False, f"atributo proibido em arena_atributo_hab: {attr}"
            if attr in flex_attrs:
                flex_cnt += 1
        if flex_cnt > 2:
            return False, f"flex_cnt={flex_cnt} > 2"
    return True, "ok"


READ_SCREEN_CASES = [
    {
        "name": "read_screen_381_formation_red",
        "image": "debug/tela(381).png",
        "expected": {
            "screen_type": "formation_screen",
            "detected_faction": "Aogiri Tree",
            "our_pc": 893251,
            "enemy_total_pc": 1400000,
        },
    },
    {
        "name": "read_screen_382_stage_details",
        "image": "debug/tela(382).png",
        "expected": {
            "screen_type": "stage_enemy_details",
            "atk": 327965,
            "def": 78614,
            "hp": 10026581,
            "attribute": "strength",
        },
    },
    {
        "name": "read_screen_383_formation_green",
        "image": "debug/tela(383).png",
        "expected": {
            "screen_type": "formation_screen",
            "detected_faction": "Aogiri Tree",
            "our_pc": 1136280,
            "enemy_total_pc": 1400000,
        },
    },
    {
        "name": "read_screen_392_arena_select",
        "image": "debug/tela(392).png",
        "expected": {
            "screen_type": "arena_select_opponent",
            "suggested_mode": "arena",
            "opponent_pcs": [1584973, 1286075, 1097229],
        },
    },
    {
        "name": "read_screen_393_arena_enemy_details",
        "image": "debug/tela(393).png",
        "expected": {
            "screen_type": "arena_enemy_details",
            "enemy_total_pc": 1286075,
            "enemy_attr_count": 5,
        },
    },
    {
        "name": "read_screen_395_hab_arena_select",
        "image": "debug/tela(395).png",
        "expected": {
            "screen_type": "arena_select_opponent",
            "suggested_mode": "arena_atributo_hab",
            "opponent_pcs": [1360922, 1146500, 167055],
        },
    },
    {
        "name": "read_screen_396_hab_arena_details",
        "image": "debug/tela(396).png",
        "expected": {
            "screen_type": "arena_enemy_details",
            "enemy_total_pc": 1146500,
            "enemy_attr_count": 5,
        },
    },
]


def check_read_screen_case(case: dict) -> tuple[bool, str]:
    img = ROOT / case["image"]
    if not img.exists():
        return False, f"imagem ausente: {case['image']}"
    code, out = run_cmd(["--read-screen", "--image", str(img), "--json"])
    if code != 0:
        return False, f"exit={code}"
    try:
        data = json.loads(out)
    except Exception as exc:
        return False, f"JSON invalido: {exc}"
    if not data.get("ok"):
        return False, f"ok=false: {data.get('message')}"
    for key, exp_val in case["expected"].items():
        if key == "opponent_pcs":
            got_pcs = [o.get("pc") for o in (data.get("opponents") or [])]
            if got_pcs != exp_val:
                return False, f"opponents={got_pcs} (esperado {exp_val})"
        elif key == "enemy_attr_count":
            got_cnt = len(data.get("enemy_attributes") or [])
            if got_cnt != exp_val:
                return False, f"enemy_attributes={got_cnt} (esperado {exp_val})"
        else:
            if data.get(key) != exp_val:
                return False, f"{key}={data.get(key)!r} (esperado {exp_val!r})"
    return True, "ok"


def check_knowledge() -> tuple[bool, str]:
    code, out = run_cmd(["--check-knowledge"])
    if code != 0:
        return False, f"exit={code}"
    if "erros=0" not in out or "avisos=0" not in out:
        return False, "esperado erros=0 e avisos=0"
    return True, "ok"


def check_inspect_case(case: dict, out_img: Path) -> tuple[bool, str]:
    img = ROOT / case["image"]
    if not img.exists():
        return False, f"imagem ausente: {case['image']}"

    args = [
        "--routine",
        case.get("routine", "full_run"),
        "--inspect",
        str(img),
        "--inspect-out",
        str(out_img),
    ]
    code, out = run_cmd(args)
    if code != 0:
        return False, f"exit={code}"

    m_state = re.search(r"Estado vencedor:\s+([A-Z0-9_]+)", out)
    got_state = m_state.group(1) if m_state else "<NONE>"
    if got_state != case["expected_state"]:
        return False, f"estado={got_state} (esperado {case['expected_state']})"

    if "expected_eligible_action" in case and case["expected_eligible_action"] is not None:
        exp_idx = case["expected_eligible_action"]
        m_first = re.search(r"action\[(\d+)\].*=> ELIGIBLE \(1st\)", out)
        got_idx = int(m_first.group(1)) if m_first else None
        if got_idx != exp_idx:
            return False, f"1st_eligible=action[{got_idx}] (esperado action[{exp_idx}])"

    for idx in case.get("forbid_actions", []):
        if re.search(rf"action\[{idx}\].*=> (?:ELIGIBLE|eligible)", out):
            return False, f"acao proibida elegivel: action[{idx}]"

    for sub in case.get("must_contain", []):
        if sub not in out:
            return False, f"substring obrigatoria ausente: {sub!r}"

    for sub in case.get("must_not_contain", []):
        if sub in out:
            return False, f"substring proibida presente: {sub!r}"

    return True, "ok"


def check_battle_case(case: dict, out_img: Path) -> tuple[bool, str]:
    img = ROOT / case["image"]
    if not img.exists():
        return False, f"imagem ausente: {case['image']}"

    args = [
        "--inspect-battle",
        str(img),
        "--team",
        str(case.get("team", 1)),
        "--inspect-out",
        str(out_img),
    ]
    code, out = run_cmd(args)
    if code != 0:
        return False, f"exit={code}"

    for sub in case.get("must_contain", []):
        if sub not in out:
            return False, f"substring obrigatoria ausente: {sub!r}"

    for sub in case.get("must_not_contain", []):
        if sub in out:
            return False, f"substring proibida presente: {sub!r}"

    return True, "ok"


def main() -> int:
    parser = argparse.ArgumentParser(description="Testes de regressão offline do tg-btc-bot")
    parser.add_argument("--filter", default="", help="Filtra casos por substring no nome")
    args = parser.parse_args()

    if not EXE_PATH.exists():
        print(f"[ERRO] Executavel nao encontrado: {EXE_PATH}")
        return 1

    cfg = json.loads(CASES_PATH.read_text(encoding="utf-8"))
    flt = args.filter.lower()

    t0 = time.perf_counter()
    passed = 0
    failed = 0

    def record(name: str, ok: bool, detail: str) -> None:
        nonlocal passed, failed
        if ok:
            passed += 1
            print(f"[PASS] {name}")
        else:
            failed += 1
            print(f"[FAIL] {name} -> {detail}")

    audit_before_exists = LAST_RUN_AUDIT_PATH.exists()
    audit_before_mtime = LAST_RUN_AUDIT_PATH.stat().st_mtime if audit_before_exists else None

    with tempfile.TemporaryDirectory() as tmpdir:
        out_img = Path(tmpdir) / "inspect_out.png"

        if not flt or flt in "unit_tests_run_audit":
            ok, detail = check_unit_tests()
            record("unit_tests_run_audit", ok, detail)

        if not flt or flt in "unit_tests_combat_memory":
            ok, detail = check_combat_memory_tests()
            record("unit_tests_combat_memory", ok, detail)

        if not flt or flt in "cli_simulate_battle_json":
            ok, detail = check_simulate_battle_json()
            record("cli_simulate_battle_json", ok, detail)

        if not flt or flt in "cli_suggest_team_json":
            ok, detail = check_suggest_team_json()
            record("cli_suggest_team_json", ok, detail)

        if cfg.get("knowledge_check", False) and (not flt or flt in "knowledge_check"):
            ok, detail = check_knowledge()
            record("knowledge_check", ok, detail)

        for case in cfg.get("inspect_cases", []):
            name = case["name"]
            if flt and flt not in name.lower():
                continue
            ok, detail = check_inspect_case(case, out_img)
            record(name, ok, detail)

        for case in cfg.get("battle_cases", []):
            name = case["name"]
            if flt and flt not in name.lower():
                continue
            ok, detail = check_battle_case(case, out_img)
            record(name, ok, detail)

        for case in READ_SCREEN_CASES:
            name = case["name"]
            if flt and flt not in name.lower():
                continue
            ok, detail = check_read_screen_case(case)
            record(name, ok, detail)

    if not flt or flt in "offline_no_last_run_mutation":
        audit_after_exists = LAST_RUN_AUDIT_PATH.exists()
        audit_after_mtime = LAST_RUN_AUDIT_PATH.stat().st_mtime if audit_after_exists else None
        if audit_before_exists != audit_after_exists or audit_before_mtime != audit_after_mtime:
            record("offline_no_last_run_mutation", False, "modos offline criaram/alteraram debug/last_run/run_audit.json")
        else:
            record("offline_no_last_run_mutation", True, "ok")

    elapsed = time.perf_counter() - t0
    total = passed + failed
    print(f"\nPassed: {passed}/{total} | Failed: {failed} | Tempo: {elapsed:.2f}s")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
