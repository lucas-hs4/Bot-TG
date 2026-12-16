#!/usr/bin/env python3
"""Testes unitarios para tools/combat_memory.py (SQLite WAL, erros caros e auto-calibracao)."""

from __future__ import annotations

import json
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import combat_memory as cm  # noqa: E402


def make_session_json(
    session_id: str,
    *,
    mode_id: str = "provacao_infinita",
    stage_label: str = "andar_41",
    source: str = "live",
    outcome: str = "victory",
    initial_win_rate: float = 0.80,
    initial_rollouts: int = 200,
    pred_enemy_drop: float = 1.0,
    actual_enemy_drop: float | None = 1.0,
    pred_ally_drop: float = 0.5,
    actual_ally_drop: float | None = 0.5,
    combat_weights_version: int = 1,
) -> dict:
    has_actual = (actual_enemy_drop is not None) or (actual_ally_drop is not None)
    return {
        "schema_version": 1,
        "session_id": session_id,
        "started_at": "2026-12-15T15:00:00",
        "finished_at": "2026-12-15T15:01:00",
        "mode_id": mode_id,
        "stage_label": stage_label,
        "objective": "WinAndSurvive",
        "source": source,
        "combat_weights_version": combat_weights_version,
        "outcome": outcome,
        "total_turns": 1,
        "final_allies_alive": 4 if outcome == "victory" else 0,
        "final_enemies_alive": 0 if outcome == "victory" else 2,
        "duration_ms": 1200.0,
        "notes": "unit_test",
        "initial_prediction": {
            "rollouts": initial_rollouts,
            "wins": int(round(initial_rollouts * initial_win_rate)),
            "losses": initial_rollouts - int(round(initial_rollouts * initial_win_rate)),
            "turn_limits": 0,
            "win_rate": initial_win_rate,
            "avg_turns_to_end": 3.0,
            "avg_allies_alive": 3.5,
            "avg_total_damage": 200000.0,
            "avg_best_single_hit": 50000.0,
            "elapsed_ms": 12.0,
        },
        "initial_allies": [
            {"side": "Ally", "slot_index": 0, "character_id": 1164, "is_backup": False},
            {"side": "Ally", "slot_index": 1, "character_id": 1175, "is_backup": False},
            {"side": "Ally", "slot_index": 2, "character_id": 1147, "is_backup": False},
            {"side": "Ally", "slot_index": 3, "character_id": 1161, "is_backup": False},
            {"side": "Ally", "slot_index": 4, "character_id": 1165, "is_backup": True},
        ],
        "initial_enemies": [
            {"side": "Enemy", "slot_index": 0, "character_id": 0, "is_backup": False},
            {"side": "Enemy", "slot_index": 1, "character_id": 0, "is_backup": False},
        ],
        "turns": [
            {
                "turn_number": 1,
                "wave_current": 1,
                "wave_total": 1,
                "action_slots_available": 4,
                "predicted_win_rate": initial_win_rate,
                "heuristic_score": 10000.0,
                "predicted_turn_damage": 150000.0,
                "predicted_best_single_hit": 45000.0,
                "predicted_kills": 1,
                "predicted_merges": 0,
                "triggers_power_burst": False,
                "triggers_weak_stun": False,
                "predicted_enemy_hp_drop_sum": pred_enemy_drop,
                "predicted_ally_hp_drop_sum": pred_ally_drop,
                "has_actual_observation": has_actual,
                "actual_enemy_hp_drop_sum": actual_enemy_drop,
                "actual_ally_hp_drop_sum": actual_ally_drop,
                "planned_actions": [{"type": "PlayCard", "card_slot": 0, "target_slot": 0}],
                "unit_deltas": [
                    {
                        "side": "Enemy",
                        "slot_index": 0,
                        "character_id": 0,
                        "hp_ratio_before": 1.0,
                        "hp_ratio_predicted": max(0.0, 1.0 - pred_enemy_drop),
                        "hp_ratio_actual": max(0.0, 1.0 - actual_enemy_drop) if actual_enemy_drop is not None else None,
                        "predicted_hp_drop_ratio": pred_enemy_drop,
                        "actual_hp_drop_ratio": actual_enemy_drop,
                    }
                ],
            }
        ],
    }


class CombatMemoryTests(unittest.TestCase):
    def test_1_idempotent_ingest_and_force_replace(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            sess_dir = tmp_path / "sessions"
            sess_dir.mkdir()
            db_path = tmp_path / "combat_memory.db"

            (sess_dir / "s1.json").write_text(
                json.dumps(make_session_json("s1")), encoding="utf-8"
            )
            (sess_dir / "corrupt.json").write_text("{bad json", encoding="utf-8")

            r1 = cm.ingest_sessions(sess_dir, db_path)
            self.assertEqual(r1["ingested"], 1)
            self.assertEqual(r1["skipped"], 0)
            self.assertEqual(r1["errors"], 1)

            r2 = cm.ingest_sessions(sess_dir, db_path)
            self.assertEqual(r2["ingested"], 0)
            self.assertEqual(r2["skipped"], 1)

            r3 = cm.ingest_sessions(sess_dir, db_path, force=True)
            self.assertEqual(r3["ingested"], 1)

            conn = sqlite3.connect(str(db_path))
            try:
                self.assertEqual(conn.execute("SELECT COUNT(*) FROM sessions").fetchone()[0], 1)
                self.assertEqual(conn.execute("SELECT COUNT(*) FROM turns").fetchone()[0], 1)
                self.assertEqual(conn.execute("SELECT COUNT(*) FROM unit_deltas").fetchone()[0], 1)
            finally:
                conn.close()

    def test_2_expensive_error_detection(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            sess_dir = tmp_path / "sessions"
            sess_dir.mkdir()
            db_path = tmp_path / "combat_memory.db"

            cases = [
                ("overconf", 0.82, "defeat"),
                ("underconf", 0.15, "victory"),
                ("normal_win", 0.85, "victory"),
                ("normal_loss", 0.50, "defeat"),
            ]
            for sid, wr, out in cases:
                (sess_dir / f"{sid}.json").write_text(
                    json.dumps(make_session_json(sid, initial_win_rate=wr, outcome=out)),
                    encoding="utf-8",
                )

            res = cm.ingest_sessions(sess_dir, db_path, expensive_threshold=0.75)
            self.assertEqual(res["ingested"], 4)
            self.assertEqual(res["expensive_errors"], 2)

            rep = cm.build_report(db_path)
            by_id = {e["session_id"]: e["reason"] for e in rep["expensive_errors"]}
            self.assertEqual(by_id, {"overconf": "overconfident_loss", "underconf": "underconfident_win"})

    def test_3_report_matchups_and_brier_score(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            sess_dir = tmp_path / "sessions"
            sess_dir.mkdir()
            db_path = tmp_path / "combat_memory.db"

            # Brier: ((0.8 - 1.0)^2 + (0.6 - 0.0)^2) / 2 = (0.04 + 0.36) / 2 = 0.20
            (sess_dir / "a.json").write_text(
                json.dumps(make_session_json("a", initial_win_rate=0.8, outcome="victory")),
                encoding="utf-8",
            )
            (sess_dir / "b.json").write_text(
                json.dumps(make_session_json("b", initial_win_rate=0.6, outcome="defeat")),
                encoding="utf-8",
            )
            cm.ingest_sessions(sess_dir, db_path)

            rep = cm.build_report(db_path)
            self.assertEqual(rep["total_sessions"], 2)
            self.assertEqual(rep["wins"], 1)
            self.assertEqual(rep["losses"], 1)
            self.assertAlmostEqual(rep["brier_score"], 0.20, places=6)
            self.assertEqual(len(rep["matchups"]), 1)
            self.assertEqual(rep["matchups"][0]["ally_team_key"], "1147,1161,1164,1175")
            self.assertEqual(rep["matchups"][0]["games"], 2)

    def test_4_auto_calibration_dry_run_vs_apply(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            sess_dir = tmp_path / "sessions"
            sess_dir.mkdir()
            db_path = tmp_path / "combat_memory.db"
            weights_copy = tmp_path / "combat_weights.json"
            shutil.copy2(ROOT / "config" / "knowledge" / "combat_weights.json", weights_copy)
            original_text = weights_copy.read_text(encoding="utf-8")

            for i in range(6):
                (sess_dir / f"live_{i}.json").write_text(
                    json.dumps(
                        make_session_json(
                            f"live_{i}",
                            mode_id="provacao_infinita",
                            source="live",
                            pred_enemy_drop=1.0,
                            actual_enemy_drop=0.60,
                            pred_ally_drop=0.5,
                            actual_ally_drop=0.70,
                        )
                    ),
                    encoding="utf-8",
                )
            cm.ingest_sessions(sess_dir, db_path)

            # 1) min_samples=10 bloqueia calibracao quando so ha 6 amostras
            blocked = cm.calibrate_weights(db_path, weights_copy, min_samples=10, apply=True)
            self.assertFalse(blocked["applied"])
            self.assertEqual(weights_copy.read_text(encoding="utf-8"), original_text)

            # 2) Dry-run nao altera arquivo em disco e grava applied=0 no historico
            dry = cm.calibrate_weights(db_path, weights_copy, min_samples=5, alpha=0.35, apply=False)
            self.assertFalse(dry["applied"])
            self.assertTrue(dry["any_changed"])
            self.assertEqual(weights_copy.read_text(encoding="utf-8"), original_text)

            # 3) Apply altera apenas provacao_infinita dentro dos clamps seguros
            applied = cm.calibrate_weights(db_path, weights_copy, min_samples=5, alpha=0.35, apply=True)
            self.assertTrue(applied["applied"])
            self.assertEqual(applied["weights_version"], 2)
            self.assertGreater(applied["calibration_samples"], 0)

            updated_json = json.loads(weights_copy.read_text(encoding="utf-8"))
            pi = updated_json["mode_multipliers"]["provacao_infinita"]
            self.assertLess(pi["enemy_dmg_taken_mult"], 1.0)
            self.assertGreaterEqual(pi["enemy_dmg_taken_mult"], 0.25)
            self.assertGreater(pi["enemy_dmg_mult"], 1.0)
            self.assertLessEqual(pi["enemy_dmg_mult"], 3.0)
            self.assertEqual(updated_json["mode_multipliers"]["default"]["enemy_dmg_taken_mult"], 1.0)
            self.assertEqual(updated_json["mode_multipliers"]["arena"]["enemy_dmg_taken_mult"], 1.0)

            conn = sqlite3.connect(str(db_path))
            try:
                hist = conn.execute(
                    "SELECT applied FROM calibration_history ORDER BY id ASC"
                ).fetchall()
                self.assertEqual([r[0] for r in hist], [0, 1])
            finally:
                conn.close()

    def test_5_cpp_to_python_integration(self) -> None:
        exe = ROOT / "build" / "Release" / "tgbot.exe"
        img = ROOT / "debug" / "tela(385).png"
        if not exe.exists() or not img.exists():
            self.skipTest("tgbot.exe ou debug/tela(385).png ausente")

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            sess_dir = tmp_path / "cpp_sessions"
            db_path = tmp_path / "cpp_memory.db"
            proc = subprocess.run(
                [
                    str(exe),
                    "--simulate-battle",
                    str(img),
                    "--team",
                    "2",
                    "--rollouts",
                    "20",
                    "--record-session",
                    "--sessions-dir",
                    str(sess_dir),
                ],
                cwd=str(ROOT),
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            res = cm.ingest_sessions(sess_dir, db_path)
            self.assertEqual(res["ingested"], 1)
            self.assertEqual(res["errors"], 0)
            rep = cm.build_report(db_path)
            self.assertEqual(rep["total_sessions"], 1)
            self.assertEqual(rep["by_source"].get("offline_sim"), 1)

    def test_6_calibrate_version_lock(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            sess_dir = tmp_path / "sessions"
            sess_dir.mkdir()
            db_path = tmp_path / "combat_memory.db"
            weights_copy = tmp_path / "combat_weights.json"
            shutil.copy2(ROOT / "config" / "knowledge" / "combat_weights.json", weights_copy)

            # 6 sessoes na versao 1
            for i in range(6):
                (sess_dir / f"v1_{i}.json").write_text(
                    json.dumps(
                        make_session_json(
                            f"v1_{i}",
                            mode_id="provacao_infinita",
                            source="live",
                            pred_enemy_drop=1.0,
                            actual_enemy_drop=0.65,
                            combat_weights_version=1,
                        )
                    ),
                    encoding="utf-8",
                )
            cm.ingest_sessions(sess_dir, db_path)

            # 1) Primeira calibracao sobe v1 -> v2
            r1 = cm.calibrate_weights(db_path, weights_copy, min_samples=5, apply=True)
            self.assertTrue(r1["applied"])
            self.assertEqual(r1["weights_version"], 2)
            self.assertEqual(r1["skipped_old_version_sessions"], 0)

            # 2) Segunda calibracao padrao deve ignorar as 6 sessoes v1 (evita dupla calibracao)
            r2 = cm.calibrate_weights(db_path, weights_copy, min_samples=5, apply=True)
            self.assertFalse(r2["applied"])
            self.assertFalse(r2["any_changed"])
            self.assertEqual(r2["weights_version"], 2)
            self.assertEqual(r2["skipped_old_version_sessions"], 6)

            # 3) Override --all-versions permite recalibrar explicitamente
            r_override = cm.calibrate_weights(
                db_path, weights_copy, min_samples=5, apply=False, all_versions=True
            )
            self.assertTrue(r_override["any_changed"])
            self.assertEqual(r_override["skipped_old_version_sessions"], 0)

            # 4) Novas sessoes na versao 2 calibram normalmente (v2 -> v3), ainda ignorando as 6 de v1
            for i in range(5):
                (sess_dir / f"v2_{i}.json").write_text(
                    json.dumps(
                        make_session_json(
                            f"v2_{i}",
                            mode_id="provacao_infinita",
                            source="live",
                            pred_enemy_drop=1.0,
                            actual_enemy_drop=0.70,
                            combat_weights_version=2,
                        )
                    ),
                    encoding="utf-8",
                )
            cm.ingest_sessions(sess_dir, db_path)
            r3 = cm.calibrate_weights(db_path, weights_copy, min_samples=5, apply=True)
            self.assertTrue(r3["applied"])
            self.assertEqual(r3["weights_version"], 3)
            self.assertEqual(r3["skipped_old_version_sessions"], 6)


if __name__ == "__main__":
    unittest.main()
