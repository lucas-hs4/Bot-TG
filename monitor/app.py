"""tg-btc-bot — Monitoramento Remoto & PWA (Fase 2.5, Somente Leitura)."""

from __future__ import annotations

import hmac
import json
import os
import sqlite3
import threading
import time
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

from flask import Flask, Response, jsonify, render_template, request, send_from_directory

BASE_DIR = Path(__file__).resolve().parent
DB_PATH = Path(os.environ.get("DB_PATH", "/app/data/telemetry.db"))
TELEMETRY_TOKEN = os.environ.get("TELEMETRY_TOKEN", "").strip()
HEARTBEAT_TIMEOUT_SEC = max(5, int(os.environ.get("HEARTBEAT_TIMEOUT_SEC", "25")))
RETENTION_HOURS = max(1, int(os.environ.get("RETENTION_HOURS", "24")))
PRUNE_INTERVAL_SEC = 60.0

app = Flask(__name__, template_folder="templates", static_folder="static")

_db_lock = threading.Lock()
_last_prune_mono = 0.0


def _now_epoch() -> float:
    return time.time()


def _now_iso() -> str:
    return datetime.now().strftime("%Y-%m-%dT%H:%M:%S")


def _get_conn() -> sqlite3.Connection:
    DB_PATH.parent.mkdir(parents=True, exist_ok=True)
    conn = sqlite3.connect(str(DB_PATH), timeout=10.0, check_same_thread=False)
    conn.row_factory = sqlite3.Row
    conn.execute("PRAGMA journal_mode=WAL;")
    conn.execute("PRAGMA synchronous=NORMAL;")
    conn.execute("PRAGMA busy_timeout=5000;")
    return conn


def init_db() -> None:
    with _db_lock:
        conn = _get_conn()
        try:
            conn.executescript(
                """
                CREATE TABLE IF NOT EXISTS runs (
                    run_id TEXT PRIMARY KEY,
                    routine TEXT NOT NULL DEFAULT '',
                    logical_day TEXT NOT NULL DEFAULT '',
                    status TEXT NOT NULL DEFAULT 'running',
                    started_at REAL NOT NULL,
                    started_iso TEXT NOT NULL DEFAULT '',
                    updated_at REAL NOT NULL,
                    finished_at REAL,
                    duration_sec REAL NOT NULL DEFAULT 0.0,
                    iterations INTEGER NOT NULL DEFAULT 0,
                    total_actions INTEGER NOT NULL DEFAULT 0,
                    fast_path_pct REAL NOT NULL DEFAULT 0.0,
                    verify_retries INTEGER NOT NULL DEFAULT 0,
                    verify_failures INTEGER NOT NULL DEFAULT 0,
                    wait_stable_timeouts INTEGER NOT NULL DEFAULT 0,
                    wait_until_timeouts INTEGER NOT NULL DEFAULT 0,
                    current_state_id TEXT NOT NULL DEFAULT '',
                    current_display_name TEXT NOT NULL DEFAULT '',
                    current_activity TEXT NOT NULL DEFAULT '',
                    nav_trail TEXT NOT NULL DEFAULT '',
                    anomaly_reason TEXT NOT NULL DEFAULT '',
                    anomaly_image TEXT NOT NULL DEFAULT ''
                );

                CREATE TABLE IF NOT EXISTS events (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    run_id TEXT NOT NULL,
                    event TEXT NOT NULL,
                    timestamp TEXT NOT NULL DEFAULT '',
                    received_at REAL NOT NULL,
                    display_name TEXT NOT NULL DEFAULT '',
                    action_label TEXT NOT NULL DEFAULT '',
                    action_count INTEGER NOT NULL DEFAULT 0,
                    activity TEXT NOT NULL DEFAULT '',
                    reason TEXT NOT NULL DEFAULT '',
                    payload_json TEXT NOT NULL DEFAULT '{}'
                );

                CREATE INDEX IF NOT EXISTS idx_runs_started_at ON runs(started_at DESC);
                CREATE INDEX IF NOT EXISTS idx_events_received_at ON events(received_at DESC);
                CREATE INDEX IF NOT EXISTS idx_events_run_id ON events(run_id);
                """
            )
            conn.commit()
        finally:
            conn.close()


def _prune_old_data(conn: sqlite3.Connection, force: bool = False) -> None:
    global _last_prune_mono
    now_mono = time.monotonic()
    if not force and (now_mono - _last_prune_mono) < PRUNE_INTERVAL_SEC:
        return
    _last_prune_mono = now_mono
    cutoff = _now_epoch() - (RETENTION_HOURS * 3600)
    conn.execute("DELETE FROM events WHERE received_at < ?", (cutoff,))
    conn.execute(
        "DELETE FROM runs WHERE status != 'running' AND COALESCE(finished_at, updated_at) < ?",
        (cutoff,),
    )


def _map_end_reason(end_reason: str) -> str:
    low = (end_reason or "").strip().lower()
    if low == "success":
        return "success"
    if "anomaly" in low or "halt" in low:
        return "anomaly_halt"
    if "stop" in low or "interrupt" in low or "sigint" in low:
        return "stopped"
    if "watchdog" in low or "stuck" in low:
        return "watchdog"
    return "error"


def _effective_run_status(row: dict[str, Any], now_epoch: float) -> str:
    status = row["status"]
    if status == "running" and (now_epoch - float(row["updated_at"])) > HEARTBEAT_TIMEOUT_SEC:
        return "signal_lost"
    return status


def _serialize_run(row: sqlite3.Row, now_epoch: float) -> dict[str, Any]:
    d = dict(row)
    eff_status = _effective_run_status(d, now_epoch)
    d["effective_status"] = eff_status
    if d["status"] == "running":
        d["elapsed_sec"] = round(max(float(d["duration_sec"]), now_epoch - float(d["started_at"])), 1)
    else:
        d["elapsed_sec"] = round(float(d["duration_sec"]), 1)
    d["seconds_since_update"] = round(max(0.0, now_epoch - float(d["updated_at"])), 1)
    return d


def _check_token() -> bool:
    expected = os.environ.get("TELEMETRY_TOKEN", TELEMETRY_TOKEN).strip()
    if not expected:
        return True
    provided = request.headers.get("X-Telemetry-Token", "")
    return hmac.compare_digest(provided, expected)


@app.route("/health", methods=["GET"])
def health() -> Response:
    return jsonify({"ok": True})


@app.route("/api/telemetry", methods=["POST"])
def ingest_telemetry() -> tuple[Response, int] | Response:
    if not _check_token():
        return jsonify({"ok": False, "error": "unauthorized"}), 401

    payload = request.get_json(silent=True)
    if not isinstance(payload, dict):
        return jsonify({"ok": False, "error": "invalid_json"}), 400

    event = str(payload.get("event", "")).strip()
    run_id = str(payload.get("run_id", "")).strip()
    if not event or not run_id:
        return jsonify({"ok": False, "error": "missing_event_or_run_id"}), 400

    now = _now_epoch()
    ts = str(payload.get("timestamp", "") or _now_iso())
    routine = str(payload.get("routine", ""))
    logical_day = str(payload.get("logical_day", ""))
    elapsed_sec = float(payload.get("elapsed_sec", 0.0) or 0.0)
    state_id = str(payload.get("state_id", ""))
    display_name = str(payload.get("display_name", ""))
    action_label = str(payload.get("action_label", ""))
    action_count = int(payload.get("action_count", 0) or 0)
    activity = str(payload.get("activity", ""))
    nav_trail = str(payload.get("nav_trail", ""))
    iterations = int(payload.get("iterations", 0) or 0)
    total_actions = int(payload.get("total_actions", 0) or 0)
    raw_json = json.dumps(payload, ensure_ascii=False)

    with _db_lock:
        conn = _get_conn()
        try:
            existing = conn.execute("SELECT run_id, status FROM runs WHERE run_id = ?", (run_id,)).fetchone()
            if existing is None:
                conn.execute(
                    """
                    INSERT INTO runs (
                        run_id, routine, logical_day, status, started_at, started_iso,
                        updated_at, duration_sec, iterations, total_actions,
                        current_state_id, current_display_name, current_activity, nav_trail
                    ) VALUES (?, ?, ?, 'running', ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                    """,
                    (
                        run_id, routine, logical_day, now, ts, now, elapsed_sec,
                        iterations, total_actions, state_id, display_name, activity, nav_trail,
                    ),
                )

            if event == "run_started":
                conn.execute(
                    """
                    UPDATE runs
                    SET routine = COALESCE(NULLIF(?, ''), routine),
                        logical_day = COALESCE(NULLIF(?, ''), logical_day),
                        status = 'running',
                        updated_at = ?,
                        current_activity = 'Iniciando rotina...'
                    WHERE run_id = ?
                    """,
                    (routine, logical_day, now, run_id),
                )
                conn.execute(
                    """
                    INSERT INTO events (
                        run_id, event, timestamp, received_at, display_name,
                        action_label, action_count, activity, reason, payload_json
                    ) VALUES (?, ?, ?, ?, ?, '', 0, ?, '', ?)
                    """,
                    (run_id, event, ts, now, routine, f"Rotina iniciada: {routine}", raw_json),
                )

            elif event == "progress":
                conn.execute(
                    """
                    UPDATE runs
                    SET routine = COALESCE(NULLIF(?, ''), routine),
                        logical_day = COALESCE(NULLIF(?, ''), logical_day),
                        updated_at = ?,
                        duration_sec = ?,
                        iterations = ?,
                        total_actions = ?,
                        current_state_id = ?,
                        current_display_name = ?,
                        current_activity = ?,
                        nav_trail = ?
                    WHERE run_id = ?
                    """,
                    (
                        routine, logical_day, now, elapsed_sec, iterations, total_actions,
                        state_id, display_name, activity, nav_trail, run_id,
                    ),
                )
                conn.execute(
                    """
                    INSERT INTO events (
                        run_id, event, timestamp, received_at, display_name,
                        action_label, action_count, activity, reason, payload_json
                    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, '', ?)
                    """,
                    (
                        run_id, event, ts, now, display_name,
                        action_label, action_count, activity, raw_json,
                    ),
                )

            elif event == "heartbeat":
                # Nao duplica linha na timeline; atualiza apenas a run ativa
                conn.execute(
                    """
                    UPDATE runs
                    SET updated_at = ?,
                        duration_sec = ?,
                        iterations = ?,
                        total_actions = ?,
                        current_state_id = COALESCE(NULLIF(?, ''), current_state_id),
                        current_display_name = COALESCE(NULLIF(?, ''), current_display_name),
                        current_activity = COALESCE(NULLIF(?, ''), current_activity),
                        nav_trail = COALESCE(NULLIF(?, ''), nav_trail)
                    WHERE run_id = ?
                    """,
                    (
                        now, elapsed_sec, iterations, total_actions,
                        state_id, display_name, activity, nav_trail, run_id,
                    ),
                )

            elif event == "anomaly_halt":
                reason = str(payload.get("reason", "ANOMALY_HALT"))
                anomaly_image = str(payload.get("anomaly_image", ""))
                last_action = str(payload.get("last_action", ""))
                act_text = f"ANOMALY_HALT ({reason}) em {display_name or state_id}"
                conn.execute(
                    """
                    UPDATE runs
                    SET status = 'anomaly_halt',
                        updated_at = ?,
                        finished_at = ?,
                        duration_sec = ?,
                        current_state_id = ?,
                        current_display_name = ?,
                        current_activity = ?,
                        nav_trail = ?,
                        anomaly_reason = ?,
                        anomaly_image = ?
                    WHERE run_id = ?
                    """,
                    (
                        now, now, elapsed_sec, state_id, display_name,
                        act_text, nav_trail, reason, anomaly_image, run_id,
                    ),
                )
                conn.execute(
                    """
                    INSERT INTO events (
                        run_id, event, timestamp, received_at, display_name,
                        action_label, action_count, activity, reason, payload_json
                    ) VALUES (?, ?, ?, ?, ?, ?, 0, ?, ?, ?)
                    """,
                    (
                        run_id, event, ts, now, display_name or state_id,
                        last_action, act_text, reason, raw_json,
                    ),
                )

            elif event == "run_finished":
                end_reason = str(payload.get("end_reason", ""))
                mapped_status = _map_end_reason(end_reason)
                duration_sec = float(payload.get("duration_sec", elapsed_sec) or elapsed_sec)
                fast_path_pct = float(payload.get("fast_path_pct", 0.0) or 0.0)
                verify_retries = int(payload.get("verify_retries", 0) or 0)
                verify_failures = int(payload.get("verify_failures", 0) or 0)
                wait_stable_to = int(payload.get("wait_stable_timeouts", 0) or 0)
                wait_until_to = int(payload.get("wait_until_timeouts", 0) or 0)

                conn.execute(
                    """
                    UPDATE runs
                    SET status = ?,
                        updated_at = ?,
                        finished_at = ?,
                        duration_sec = ?,
                        iterations = ?,
                        total_actions = ?,
                        fast_path_pct = ?,
                        verify_retries = ?,
                        verify_failures = ?,
                        wait_stable_timeouts = ?,
                        wait_until_timeouts = ?,
                        current_activity = ?
                    WHERE run_id = ?
                    """,
                    (
                        mapped_status, now, now, duration_sec, iterations, total_actions,
                        fast_path_pct, verify_retries, verify_failures,
                        wait_stable_to, wait_until_to,
                        f"Finalizado ({end_reason or mapped_status})", run_id,
                    ),
                )
                conn.execute(
                    """
                    INSERT INTO events (
                        run_id, event, timestamp, received_at, display_name,
                        action_label, action_count, activity, reason, payload_json
                    ) VALUES (?, ?, ?, ?, ?, '', 0, ?, ?, ?)
                    """,
                    (
                        run_id, event, ts, now, routine,
                        f"Run encerrada: {end_reason or mapped_status} ({duration_sec:.1f}s)",
                        end_reason, raw_json,
                    ),
                )

            else:
                conn.execute(
                    """
                    INSERT INTO events (
                        run_id, event, timestamp, received_at, display_name,
                        action_label, action_count, activity, reason, payload_json
                    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, '', ?)
                    """,
                    (
                        run_id, event, ts, now, display_name,
                        action_label, action_count, activity or event, raw_json,
                    ),
                )

            _prune_old_data(conn)
            conn.commit()
        finally:
            conn.close()

    return jsonify({"ok": True, "event": event, "run_id": run_id})


@app.route("/api/status", methods=["GET"])
def api_status() -> Response:
    now = _now_epoch()
    cutoff = now - (RETENTION_HOURS * 3600)
    with _db_lock:
        conn = _get_conn()
        try:
            latest = conn.execute(
                "SELECT * FROM runs ORDER BY started_at DESC LIMIT 1"
            ).fetchone()
            last_anomaly = conn.execute(
                """
                SELECT * FROM runs
                WHERE status = 'anomaly_halt' AND updated_at >= ?
                ORDER BY updated_at DESC LIMIT 1
                """,
                (cutoff,),
            ).fetchone()
        finally:
            conn.close()

    if latest is None:
        return jsonify(
            {
                "state": "idle",
                "run": None,
                "last_anomaly": None,
                "server_time": _now_iso(),
                "heartbeat_timeout_sec": HEARTBEAT_TIMEOUT_SEC,
            }
        )

    run_data = _serialize_run(latest, now)
    eff = run_data["effective_status"]
    if eff == "running":
        top_state = "online"
    elif eff == "anomaly_halt":
        top_state = "anomaly_halt"
    elif eff == "signal_lost":
        top_state = "signal_lost"
    else:
        top_state = "idle"

    return jsonify(
        {
            "state": top_state,
            "run": run_data,
            "last_anomaly": _serialize_run(last_anomaly, now) if last_anomaly else None,
            "server_time": _now_iso(),
            "heartbeat_timeout_sec": HEARTBEAT_TIMEOUT_SEC,
        }
    )


@app.route("/api/history", methods=["GET"])
def api_history() -> Response:
    limit = min(500, max(1, int(request.args.get("limit", "150"))))
    now = _now_epoch()
    cutoff = now - (RETENTION_HOURS * 3600)

    with _db_lock:
        conn = _get_conn()
        try:
            run_rows = conn.execute(
                """
                SELECT * FROM runs
                WHERE started_at >= ? OR status = 'running'
                ORDER BY started_at DESC
                LIMIT 50
                """,
                (cutoff,),
            ).fetchall()
            event_rows = conn.execute(
                """
                SELECT id, run_id, event, timestamp, received_at,
                       display_name, action_label, action_count, activity, reason
                FROM events
                WHERE received_at >= ?
                ORDER BY id DESC
                LIMIT ?
                """,
                (cutoff, limit),
            ).fetchall()
        finally:
            conn.close()

    return jsonify(
        {
            "runs": [_serialize_run(r, now) for r in run_rows],
            "events": [dict(e) for e in event_rows],
        }
    )


@app.route("/", methods=["GET"])
def index() -> str:
    return render_template("index.html")


@app.route("/manifest.json", methods=["GET"])
def manifest() -> Response:
    return send_from_directory(app.static_folder, "manifest.json", mimetype="application/manifest+json")


@app.route("/sw.js", methods=["GET"])
def service_worker() -> Response:
    return send_from_directory(app.static_folder, "sw.js", mimetype="application/javascript")


init_db()

if __name__ == "__main__":
    port = int(os.environ.get("PORT", "5000"))
    app.run(host="0.0.0.0", port=port, debug=False)
