#!/usr/bin/env python3
"""Memoria de combate SQLite (WAL) e auto-calibracao de combat_weights.json."""

from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import sqlite3
import statistics
import sys
from pathlib import Path
from typing import Any

DEFAULT_SESSIONS_DIR = Path("data/combat_sessions")
DEFAULT_DB_PATH = Path("data/combat_memory.db")
DEFAULT_WEIGHTS_PATH = Path("config/knowledge/combat_weights.json")

SCHEMA_SQL = """
PRAGMA journal_mode=WAL;
PRAGMA foreign_keys=ON;

CREATE TABLE IF NOT EXISTS sessions (
    session_id TEXT PRIMARY KEY,
    file_name TEXT,
    schema_version INTEGER,
    started_at TEXT,
    finished_at TEXT,
    mode_id TEXT,
    stage_label TEXT,
    objective TEXT,
    source TEXT,
    combat_weights_version INTEGER,
    outcome TEXT,
    total_turns INTEGER,
    final_allies_alive INTEGER,
    final_enemies_alive INTEGER,
    duration_ms REAL,
    initial_rollouts INTEGER,
    initial_win_rate REAL,
    initial_avg_turns REAL,
    initial_avg_total_damage REAL,
    initial_avg_best_single_hit REAL,
    ally_team_key TEXT,
    enemy_team_key TEXT,
    is_expensive_error INTEGER NOT NULL DEFAULT 0,
    expensive_error_reason TEXT,
    notes TEXT,
    ingested_at TEXT
);

CREATE TABLE IF NOT EXISTS turns (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    session_id TEXT NOT NULL REFERENCES sessions(session_id) ON DELETE CASCADE,
    turn_number INTEGER,
    wave_current INTEGER,
    wave_total INTEGER,
    action_slots_available INTEGER,
    predicted_win_rate REAL,
    heuristic_score REAL,
    predicted_turn_damage REAL,
    predicted_best_single_hit REAL,
    predicted_kills INTEGER,
    predicted_merges INTEGER,
    triggers_power_burst INTEGER,
    triggers_weak_stun INTEGER,
    predicted_enemy_hp_drop_sum REAL,
    predicted_ally_hp_drop_sum REAL,
    has_actual_observation INTEGER,
    actual_enemy_hp_drop_sum REAL,
    actual_ally_hp_drop_sum REAL,
    actions_json TEXT
);

CREATE TABLE IF NOT EXISTS unit_deltas (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    session_id TEXT NOT NULL REFERENCES sessions(session_id) ON DELETE CASCADE,
    turn_number INTEGER,
    side TEXT,
    slot_index INTEGER,
    character_id INTEGER,
    hp_ratio_before REAL,
    hp_ratio_predicted REAL,
    hp_ratio_actual REAL,
    predicted_hp_drop_ratio REAL,
    actual_hp_drop_ratio REAL
);

CREATE TABLE IF NOT EXISTS calibration_history (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    ran_at TEXT,
    mode_id TEXT,
    samples_used INTEGER,
    old_multipliers_json TEXT,
    new_multipliers_json TEXT,
    applied INTEGER,
    notes TEXT
);
"""


def utc_now_iso() -> str:
    return dt.datetime.now(dt.timezone.utc).replace(microsecond=0).isoformat()


def connect_db(db_path: Path) -> sqlite3.Connection:
    db_path.parent.mkdir(parents=True, exist_ok=True)
    conn = sqlite3.connect(str(db_path))
    conn.row_factory = sqlite3.Row
    conn.executescript(SCHEMA_SQL)
    cols = {r[1] for r in conn.execute("PRAGMA table_info(sessions)").fetchall()}
    if "combat_weights_version" not in cols:
        conn.execute("ALTER TABLE sessions ADD COLUMN combat_weights_version INTEGER DEFAULT 1")
    conn.execute("PRAGMA foreign_keys=ON;")
    return conn


def build_ally_team_key(initial_allies: list[dict[str, Any]]) -> str:
    ids = sorted(
        int(u.get("character_id", 0))
        for u in initial_allies
        if not u.get("is_backup", False) and int(u.get("character_id", 0)) > 0
    )
    if ids:
        return ",".join(str(i) for i in ids)
    return f"unknown_x{len(initial_allies)}"


def build_enemy_team_key(initial_enemies: list[dict[str, Any]], stage_label: str) -> str:
    ids = sorted(
        int(u.get("character_id", 0))
        for u in initial_enemies
        if not u.get("is_backup", False) and int(u.get("character_id", 0)) > 0
    )
    if ids:
        return ",".join(str(i) for i in ids)
    if stage_label:
        return stage_label
    return f"unknown_x{len(initial_enemies)}"


def detect_expensive_error(
    initial_rollouts: int,
    initial_win_rate: float,
    outcome: str,
    threshold: float = 0.75,
) -> tuple[int, str]:
    if initial_rollouts <= 0 or outcome not in ("victory", "defeat"):
        return 0, ""
    if initial_win_rate >= threshold and outcome == "defeat":
        return 1, "overconfident_loss"
    if initial_win_rate <= (1.0 - threshold) and outcome == "victory":
        return 1, "underconfident_win"
    return 0, ""


def ingest_sessions(
    sessions_dir: Path,
    db_path: Path,
    force: bool = False,
    expensive_threshold: float = 0.75,
) -> dict[str, int]:
    summary = {"ingested": 0, "skipped": 0, "errors": 0, "expensive_errors": 0}
    conn = connect_db(db_path)
    try:
        if not sessions_dir.exists():
            return summary

        files = sorted(sessions_dir.glob("*.json"), key=lambda p: p.name)
        for file_path in files:
            try:
                data = json.loads(file_path.read_text(encoding="utf-8"))
                if not isinstance(data, dict) or not data.get("session_id"):
                    raise ValueError("JSON sem session_id valido")
            except Exception as exc:
                print(f"[WARN] Ignorando JSON invalido '{file_path.name}': {exc}", file=sys.stderr)
                summary["errors"] += 1
                continue

            session_id = str(data["session_id"])
            exists = conn.execute(
                "SELECT 1 FROM sessions WHERE session_id = ?", (session_id,)
            ).fetchone()
            if exists and not force:
                summary["skipped"] += 1
                continue

            if exists and force:
                conn.execute("DELETE FROM sessions WHERE session_id = ?", (session_id,))

            init_pred = data.get("initial_prediction") or {}
            init_rollouts = int(init_pred.get("rollouts", 0) or 0)
            init_win_rate = float(init_pred.get("win_rate", 0.0) or 0.0)
            outcome = str(data.get("outcome", "unknown"))
            is_exp, exp_reason = detect_expensive_error(
                init_rollouts, init_win_rate, outcome, expensive_threshold
            )
            if is_exp:
                summary["expensive_errors"] += 1

            ally_key = build_ally_team_key(data.get("initial_allies") or [])
            enemy_key = build_enemy_team_key(
                data.get("initial_enemies") or [], str(data.get("stage_label", ""))
            )

            with conn:
                conn.execute(
                    """
                    INSERT INTO sessions (
                        session_id, file_name, schema_version, started_at, finished_at,
                        mode_id, stage_label, objective, source, combat_weights_version,
                        outcome, total_turns, final_allies_alive, final_enemies_alive,
                        duration_ms, initial_rollouts, initial_win_rate, initial_avg_turns,
                        initial_avg_total_damage, initial_avg_best_single_hit,
                        ally_team_key, enemy_team_key, is_expensive_error,
                        expensive_error_reason, notes, ingested_at
                    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                    """,
                    (
                        session_id,
                        file_path.name,
                        int(data.get("schema_version", 1)),
                        str(data.get("started_at", "")),
                        str(data.get("finished_at", "")),
                        str(data.get("mode_id", "default")),
                        str(data.get("stage_label", "")),
                        str(data.get("objective", "")),
                        str(data.get("source", "live")),
                        int(data.get("combat_weights_version", 1)),
                        outcome,
                        int(data.get("total_turns", len(data.get("turns") or []))),
                        int(data.get("final_allies_alive", 0)),
                        int(data.get("final_enemies_alive", 0)),
                        float(data.get("duration_ms", 0.0)),
                        init_rollouts,
                        init_win_rate,
                        float(init_pred.get("avg_turns_to_end", 0.0) or 0.0),
                        float(init_pred.get("avg_total_damage", 0.0) or 0.0),
                        float(init_pred.get("avg_best_single_hit", 0.0) or 0.0),
                        ally_key,
                        enemy_key,
                        is_exp,
                        exp_reason,
                        str(data.get("notes", "")),
                        utc_now_iso(),
                    ),
                )

                for t in data.get("turns") or []:
                    turn_num = int(t.get("turn_number", 0))
                    conn.execute(
                        """
                        INSERT INTO turns (
                            session_id, turn_number, wave_current, wave_total,
                            action_slots_available, predicted_win_rate, heuristic_score,
                            predicted_turn_damage, predicted_best_single_hit,
                            predicted_kills, predicted_merges, triggers_power_burst,
                            triggers_weak_stun, predicted_enemy_hp_drop_sum,
                            predicted_ally_hp_drop_sum, has_actual_observation,
                            actual_enemy_hp_drop_sum, actual_ally_hp_drop_sum, actions_json
                        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                        """,
                        (
                            session_id,
                            turn_num,
                            int(t.get("wave_current", 1)),
                            int(t.get("wave_total", 1)),
                            int(t.get("action_slots_available", 0)),
                            float(t.get("predicted_win_rate", 0.0)),
                            float(t.get("heuristic_score", 0.0)),
                            float(t.get("predicted_turn_damage", 0.0)),
                            float(t.get("predicted_best_single_hit", 0.0)),
                            int(t.get("predicted_kills", 0)),
                            int(t.get("predicted_merges", 0)),
                            1 if t.get("triggers_power_burst") else 0,
                            1 if t.get("triggers_weak_stun") else 0,
                            float(t.get("predicted_enemy_hp_drop_sum", 0.0)),
                            float(t.get("predicted_ally_hp_drop_sum", 0.0)),
                            1 if t.get("has_actual_observation") else 0,
                            t.get("actual_enemy_hp_drop_sum"),
                            t.get("actual_ally_hp_drop_sum"),
                            json.dumps(t.get("planned_actions") or [], ensure_ascii=False),
                        ),
                    )

                    for d in t.get("unit_deltas") or []:
                        conn.execute(
                            """
                            INSERT INTO unit_deltas (
                                session_id, turn_number, side, slot_index, character_id,
                                hp_ratio_before, hp_ratio_predicted, hp_ratio_actual,
                                predicted_hp_drop_ratio, actual_hp_drop_ratio
                            ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                            """,
                            (
                                session_id,
                                turn_num,
                                str(d.get("side", "")),
                                int(d.get("slot_index", -1)),
                                int(d.get("character_id", 0)),
                                float(d.get("hp_ratio_before", 0.0)),
                                float(d.get("hp_ratio_predicted", 0.0)),
                                d.get("hp_ratio_actual"),
                                float(d.get("predicted_hp_drop_ratio", 0.0)),
                                d.get("actual_hp_drop_ratio"),
                            ),
                        )

            summary["ingested"] += 1
        return summary
    finally:
        conn.close()


def build_report(
    db_path: Path,
    mode_filter: str | None = None,
    source_filter: str | None = None,
) -> dict[str, Any]:
    conn = connect_db(db_path)
    try:
        where_clauses: list[str] = []
        params: list[Any] = []
        if mode_filter:
            where_clauses.append("mode_id = ?")
            params.append(mode_filter)
        if source_filter:
            where_clauses.append("source = ?")
            params.append(source_filter)
        where_sql = (" WHERE " + " AND ".join(where_clauses)) if where_clauses else ""

        sessions = conn.execute(f"SELECT * FROM sessions{where_sql}", params).fetchall()

        total = len(sessions)
        wins = sum(1 for s in sessions if s["outcome"] == "victory")
        losses = sum(1 for s in sessions if s["outcome"] == "defeat")
        other = total - wins - losses

        brier_terms: list[float] = []
        pred_rates: list[float] = []
        by_mode: dict[str, dict[str, int]] = {}
        by_source: dict[str, int] = {}
        expensive_list: list[dict[str, Any]] = []
        matchup_acc: dict[tuple[str, str, str], dict[str, Any]] = {}

        for s in sessions:
            m_id = str(s["mode_id"])
            src = str(s["source"])
            by_source[src] = by_source.get(src, 0) + 1
            m_entry = by_mode.setdefault(m_id, {"total": 0, "wins": 0, "losses": 0, "other": 0})
            m_entry["total"] += 1
            if s["outcome"] == "victory":
                m_entry["wins"] += 1
            elif s["outcome"] == "defeat":
                m_entry["losses"] += 1
            else:
                m_entry["other"] += 1

            if s["initial_rollouts"] > 0:
                pred_rates.append(float(s["initial_win_rate"]))
                if s["outcome"] in ("victory", "defeat"):
                    y = 1.0 if s["outcome"] == "victory" else 0.0
                    brier_terms.append((float(s["initial_win_rate"]) - y) ** 2)

            if s["is_expensive_error"]:
                expensive_list.append(
                    {
                        "session_id": s["session_id"],
                        "mode_id": m_id,
                        "stage_label": s["stage_label"],
                        "initial_win_rate": float(s["initial_win_rate"]),
                        "outcome": s["outcome"],
                        "reason": s["expensive_error_reason"],
                    }
                )

            mk = (m_id, str(s["ally_team_key"]), str(s["enemy_team_key"]))
            me = matchup_acc.setdefault(
                mk, {"games": 0, "wins": 0, "losses": 0, "pred_sum": 0.0, "pred_cnt": 0}
            )
            me["games"] += 1
            if s["outcome"] == "victory":
                me["wins"] += 1
            elif s["outcome"] == "defeat":
                me["losses"] += 1
            if s["initial_rollouts"] > 0:
                me["pred_sum"] += float(s["initial_win_rate"])
                me["pred_cnt"] += 1

        # Acuracia previsto vs real por modo
        turn_where = ["t.has_actual_observation = 1"]
        turn_params: list[Any] = []
        if mode_filter:
            turn_where.append("s.mode_id = ?")
            turn_params.append(mode_filter)
        if source_filter:
            turn_where.append("s.source = ?")
            turn_params.append(source_filter)
        obs_rows = conn.execute(
            f"""
            SELECT s.mode_id, t.predicted_enemy_hp_drop_sum, t.actual_enemy_hp_drop_sum,
                   t.predicted_ally_hp_drop_sum, t.actual_ally_hp_drop_sum
            FROM turns t
            JOIN sessions s ON s.session_id = t.session_id
            WHERE {' AND '.join(turn_where)}
            """,
            turn_params,
        ).fetchall()

        acc_by_mode_raw: dict[str, dict[str, list[float]]] = {}
        for r in obs_rows:
            m_id = str(r["mode_id"])
            bucket = acc_by_mode_raw.setdefault(
                m_id, {"enemy_ratios": [], "enemy_errs": [], "ally_ratios": [], "ally_errs": []}
            )
            pe = float(r["predicted_enemy_hp_drop_sum"] or 0.0)
            ae = r["actual_enemy_hp_drop_sum"]
            if ae is not None:
                ae_f = float(ae)
                bucket["enemy_errs"].append(abs(ae_f - pe))
                if pe >= 0.05:
                    bucket["enemy_ratios"].append(ae_f / pe)
            pa = float(r["predicted_ally_hp_drop_sum"] or 0.0)
            aa = r["actual_ally_hp_drop_sum"]
            if aa is not None:
                aa_f = float(aa)
                bucket["ally_errs"].append(abs(aa_f - pa))
                if pa >= 0.05:
                    bucket["ally_ratios"].append(aa_f / pa)

        accuracy_by_mode: dict[str, dict[str, Any]] = {}
        for m_id, b in acc_by_mode_raw.items():
            accuracy_by_mode[m_id] = {
                "enemy_ratio_samples": len(b["enemy_ratios"]),
                "enemy_median_ratio": statistics.median(b["enemy_ratios"]) if b["enemy_ratios"] else None,
                "enemy_mae": statistics.mean(b["enemy_errs"]) if b["enemy_errs"] else None,
                "ally_ratio_samples": len(b["ally_ratios"]),
                "ally_median_ratio": statistics.median(b["ally_ratios"]) if b["ally_ratios"] else None,
                "ally_mae": statistics.mean(b["ally_errs"]) if b["ally_errs"] else None,
            }

        matchups: list[dict[str, Any]] = []
        for (m_id, ally_k, enemy_k), me in sorted(matchup_acc.items()):
            decided = me["wins"] + me["losses"]
            matchups.append(
                {
                    "mode_id": m_id,
                    "ally_team_key": ally_k,
                    "enemy_team_key": enemy_k,
                    "games": me["games"],
                    "wins": me["wins"],
                    "losses": me["losses"],
                    "actual_win_rate": (me["wins"] / decided) if decided > 0 else None,
                    "avg_predicted_win_rate": (me["pred_sum"] / me["pred_cnt"]) if me["pred_cnt"] > 0 else None,
                }
            )

        decided_total = wins + losses
        return {
            "total_sessions": total,
            "wins": wins,
            "losses": losses,
            "other": other,
            "actual_win_rate": (wins / decided_total) if decided_total > 0 else None,
            "avg_predicted_win_rate": statistics.mean(pred_rates) if pred_rates else None,
            "brier_score": statistics.mean(brier_terms) if brier_terms else None,
            "by_mode": by_mode,
            "by_source": by_source,
            "expensive_errors": expensive_list,
            "accuracy_by_mode": accuracy_by_mode,
            "matchups": matchups,
        }
    finally:
        conn.close()


def _clamp(val: float, lo: float, hi: float) -> float:
    return max(lo, min(hi, val))


def calibrate_weights(
    db_path: Path,
    weights_path: Path,
    min_samples: int = 5,
    alpha: float = 0.35,
    include_offline: bool = False,
    apply: bool = False,
    all_versions: bool = False,
) -> dict[str, Any]:
    weights = json.loads(weights_path.read_text(encoding="utf-8"))
    current_version = int(weights.get("version", 1))
    mode_mults: dict[str, dict[str, float]] = weights.setdefault("mode_multipliers", {})
    mode_mults.setdefault(
        "default", {"ally_dmg_mult": 1.0, "enemy_dmg_mult": 1.0, "enemy_dmg_taken_mult": 1.0}
    )

    conn = connect_db(db_path)
    try:
        base_where = "t.has_actual_observation = 1"
        if not include_offline:
            base_where += " AND s.source = 'live'"

        skipped_old_version_sessions = 0
        where_sql = base_where
        params: list[Any] = []
        if not all_versions:
            skipped_row = conn.execute(
                f"""
                SELECT COUNT(DISTINCT s.session_id) AS cnt
                FROM turns t
                JOIN sessions s ON s.session_id = t.session_id
                WHERE {base_where} AND COALESCE(s.combat_weights_version, 1) != ?
                """,
                (current_version,),
            ).fetchone()
            skipped_old_version_sessions = int(skipped_row["cnt"]) if skipped_row else 0
            where_sql += " AND COALESCE(s.combat_weights_version, 1) = ?"
            params.append(current_version)

        rows = conn.execute(
            f"""
            SELECT s.mode_id, t.predicted_enemy_hp_drop_sum, t.actual_enemy_hp_drop_sum,
                   t.predicted_ally_hp_drop_sum, t.actual_ally_hp_drop_sum
            FROM turns t
            JOIN sessions s ON s.session_id = t.session_id
            WHERE {where_sql}
            """,
            params,
        ).fetchall()

        per_mode: dict[str, dict[str, list[float]]] = {}
        for r in rows:
            m_id = str(r["mode_id"] or "default")
            bucket = per_mode.setdefault(m_id, {"enemy_ratios": [], "ally_ratios": []})
            pe = float(r["predicted_enemy_hp_drop_sum"] or 0.0)
            ae = r["actual_enemy_hp_drop_sum"]
            if ae is not None and pe >= 0.05:
                bucket["enemy_ratios"].append(float(ae) / pe)
            pa = float(r["predicted_ally_hp_drop_sum"] or 0.0)
            aa = r["actual_ally_hp_drop_sum"]
            if aa is not None and pa >= 0.05:
                bucket["ally_ratios"].append(float(aa) / pa)

        proposals: dict[str, Any] = {}
        any_changed = False
        total_samples_used = 0
        ran_at = utc_now_iso()

        for m_id, bucket in sorted(per_mode.items()):
            cur = dict(
                mode_mults.get(
                    m_id,
                    {"ally_dmg_mult": 1.0, "enemy_dmg_mult": 1.0, "enemy_dmg_taken_mult": 1.0},
                )
            )
            new_vals = dict(cur)
            mode_samples = 0
            notes_parts: list[str] = []

            if len(bucket["enemy_ratios"]) >= min_samples:
                med = statistics.median(bucket["enemy_ratios"])
                step_ratio = _clamp(med, 0.70, 1.30)
                old_v = float(cur["enemy_dmg_taken_mult"])
                target = old_v * step_ratio
                updated = _clamp(old_v * (1.0 - alpha) + target * alpha, 0.25, 3.0)
                new_vals["enemy_dmg_taken_mult"] = round(updated, 4)
                mode_samples += len(bucket["enemy_ratios"])
                notes_parts.append(f"enemy_dmg_taken_mult: med={med:.3f} (n={len(bucket['enemy_ratios'])})")

            if len(bucket["ally_ratios"]) >= min_samples:
                med = statistics.median(bucket["ally_ratios"])
                step_ratio = _clamp(med, 0.70, 1.30)
                old_v = float(cur["enemy_dmg_mult"])
                target = old_v * step_ratio
                updated = _clamp(old_v * (1.0 - alpha) + target * alpha, 0.25, 3.0)
                new_vals["enemy_dmg_mult"] = round(updated, 4)
                mode_samples += len(bucket["ally_ratios"])
                notes_parts.append(f"enemy_dmg_mult: med={med:.3f} (n={len(bucket['ally_ratios'])})")

            if mode_samples == 0:
                continue

            changed = new_vals != cur
            proposals[m_id] = {
                "samples_used": mode_samples,
                "old": cur,
                "new": new_vals,
                "changed": changed,
                "notes": "; ".join(notes_parts),
            }
            if changed:
                any_changed = True
                total_samples_used += mode_samples
                if apply:
                    mode_mults[m_id] = new_vals

            with conn:
                conn.execute(
                    """
                    INSERT INTO calibration_history (
                        ran_at, mode_id, samples_used, old_multipliers_json,
                        new_multipliers_json, applied, notes
                    ) VALUES (?, ?, ?, ?, ?, ?, ?)
                    """,
                    (
                        ran_at,
                        m_id,
                        mode_samples,
                        json.dumps(cur, sort_keys=True),
                        json.dumps(new_vals, sort_keys=True),
                        1 if (apply and changed) else 0,
                        "; ".join(notes_parts),
                    ),
                )

        applied_now = bool(apply and any_changed)
        if applied_now:
            weights["version"] = int(weights.get("version", 1)) + 1
            weights["calibration_samples"] = int(weights.get("calibration_samples", 0)) + total_samples_used
            tmp_path = weights_path.with_suffix(".json.tmp")
            tmp_path.write_text(json.dumps(weights, indent=2) + "\n", encoding="utf-8")
            os.replace(tmp_path, weights_path)

        return {
            "applied": applied_now,
            "any_changed": any_changed,
            "weights_version": int(weights.get("version", 1)),
            "calibration_samples": int(weights.get("calibration_samples", 0)),
            "skipped_old_version_sessions": skipped_old_version_sessions,
            "proposals": proposals,
        }
    finally:
        conn.close()


def _print_human_report(rep: dict[str, Any]) -> None:
    print(
        f"Sessoes: total={rep['total_sessions']} | W={rep['wins']} L={rep['losses']} other={rep['other']}"
    )
    if rep["actual_win_rate"] is not None:
        print(f"  WinRate Real: {rep['actual_win_rate'] * 100:.1f}%")
    if rep["avg_predicted_win_rate"] is not None:
        print(f"  WinRate Previsto Medio: {rep['avg_predicted_win_rate'] * 100:.1f}%")
    if rep["brier_score"] is not None:
        print(f"  Brier Score: {rep['brier_score']:.4f}")
    print(f"  Erros Caros: {len(rep['expensive_errors'])}")
    for ee in rep["expensive_errors"]:
        print(
            f"    - {ee['session_id']} [{ee['mode_id']}] pred={ee['initial_win_rate']:.2f} "
            f"outcome={ee['outcome']} ({ee['reason']})"
        )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Memoria de combate SQLite e auto-calibracao.")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_ing = sub.add_parser("ingest", help="Ingere JSONs de sessoes de combate no SQLite.")
    p_ing.add_argument("--sessions-dir", type=Path, default=DEFAULT_SESSIONS_DIR)
    p_ing.add_argument("--db", type=Path, default=DEFAULT_DB_PATH)
    p_ing.add_argument("--force", action="store_true")
    p_ing.add_argument("--expensive-threshold", type=float, default=0.75)

    p_rep = sub.add_parser("report", help="Gera relatorio de acuracia, erros caros e matchups.")
    p_rep.add_argument("--db", type=Path, default=DEFAULT_DB_PATH)
    p_rep.add_argument("--mode", default=None)
    p_rep.add_argument("--source", default=None)
    p_rep.add_argument("--json", action="store_true", dest="as_json")

    p_cal = sub.add_parser("calibrate", help="Calcula (ou aplica) calibracao de combat_weights.json.")
    p_cal.add_argument("--db", type=Path, default=DEFAULT_DB_PATH)
    p_cal.add_argument("--weights", type=Path, default=DEFAULT_WEIGHTS_PATH)
    p_cal.add_argument("--min-samples", type=int, default=5)
    p_cal.add_argument("--alpha", type=float, default=0.35)
    p_cal.add_argument("--include-offline", action="store_true")
    p_cal.add_argument("--all-versions", action="store_true")
    p_cal.add_argument("--apply", action="store_true")
    p_cal.add_argument("--json", action="store_true", dest="as_json")

    args = parser.parse_args(argv)

    if args.cmd == "ingest":
        res = ingest_sessions(args.sessions_dir, args.db, args.force, args.expensive_threshold)
        print(
            f"Ingest: ingested={res['ingested']} skipped={res['skipped']} "
            f"errors={res['errors']} expensive_errors={res['expensive_errors']}"
        )
        return 0

    if args.cmd == "report":
        rep = build_report(args.db, args.mode, args.source)
        if args.as_json:
            print(json.dumps(rep, indent=2, ensure_ascii=False))
        else:
            _print_human_report(rep)
        return 0

    if args.cmd == "calibrate":
        res = calibrate_weights(
            args.db,
            args.weights,
            min_samples=args.min_samples,
            alpha=args.alpha,
            include_offline=args.include_offline,
            apply=args.apply,
            all_versions=args.all_versions,
        )
        if args.as_json:
            print(json.dumps(res, indent=2, ensure_ascii=False))
        else:
            print(
                f"Calibrate: applied={res['applied']} any_changed={res['any_changed']} "
                f"version={res['weights_version']} samples={res['calibration_samples']} "
                f"skipped_old_version={res['skipped_old_version_sessions']}"
            )
            for m_id, prop in res["proposals"].items():
                print(f"  [{m_id}] {prop['notes']} -> {prop['new']}")
        return 0

    return 1


if __name__ == "__main__":
    sys.exit(main())
