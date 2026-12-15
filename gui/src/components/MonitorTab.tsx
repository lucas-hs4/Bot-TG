import React, { useCallback, useEffect, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { MonitorResponse } from "../types";

interface MonitorTabProps {
  active: boolean;
  botRunning: boolean;
}

const fmtDuration = (sec: unknown): string => {
  const s = Math.max(0, Math.round(Number(sec) || 0));
  const m = Math.floor(s / 60);
  const r = s % 60;
  return m > 0 ? `${m}m ${r}s` : `${r}s`;
};

const fmtTime = (iso: unknown): string => {
  if (!iso) return "—";
  const parts = String(iso).split("T");
  return parts.length > 1 ? parts[1].slice(0, 8) : String(iso);
};

export const MonitorTab: React.FC<MonitorTabProps> = ({ active, botRunning }) => {
  const [statusRes, setStatusRes] = useState<MonitorResponse | null>(null);
  const [historyRes, setHistoryRes] = useState<MonitorResponse | null>(null);
  const [loading, setLoading] = useState(false);
  const [alertsOnly, setAlertsOnly] = useState(false);

  const refresh = useCallback(async () => {
    setLoading(true);
    try {
      const [st, hist] = await Promise.all([
        invoke<MonitorResponse>("fetch_monitor_status"),
        invoke<MonitorResponse>("fetch_monitor_history"),
      ]);
      setStatusRes(st);
      setHistoryRes(hist);
    } catch (err) {
      setStatusRes({
        ok: false,
        base_url: null,
        data: null,
        error: String(err),
      });
    } finally {
      setLoading(false);
    }
  }, []);

  useEffect(() => {
    if (!active) return;
    refresh();

    const intervalMs = botRunning ? 3000 : 10000;
    const timer = window.setInterval(() => {
      if (!document.hidden) {
        refresh();
      }
    }, intervalMs);

    return () => window.clearInterval(timer);
  }, [active, botRunning, refresh]);

  const statusData = (statusRes?.data ?? {}) as Record<string, unknown>;
  const run = (statusData.run ?? null) as Record<string, unknown> | null;
  const lastAnomaly = (statusData.last_anomaly ?? null) as Record<string, unknown> | null;
  const anom =
    run && run.effective_status === "anomaly_halt" ? run : lastAnomaly;

  const historyData = (historyRes?.data ?? {}) as Record<string, unknown>;
  const runs = Array.isArray(historyData.runs)
    ? (historyData.runs as Record<string, unknown>[])
    : [];
  const allEvents = Array.isArray(historyData.events)
    ? (historyData.events as Record<string, unknown>[])
    : [];

  const filteredEvents = alertsOnly
    ? allEvents.filter(
        (e) =>
          e.event === "anomaly_halt" ||
          (typeof e.reason === "string" &&
            e.reason.length > 0 &&
            e.reason.toLowerCase() !== "success")
      )
    : allEvents;

  const baseUrl = statusRes?.base_url || historyRes?.base_url;

  return (
    <div className="scroll-pane">
      <div className="card">
        <div className="card-header">
          <div>
            <h3>Monitoramento Remoto</h3>
            <div className="muted">
              Endpoint: {baseUrl ?? "nao configurado"} · Atualizacao:{" "}
              {fmtTime(statusData.server_time)}
            </div>
          </div>
          <button className="btn btn-sm" onClick={refresh} disabled={loading}>
            {loading ? "Atualizando..." : "Atualizar agora"}
          </button>
        </div>

        {statusRes && !statusRes.ok ? (
          <div className="alert-banner">
            <strong>Monitoramento indisponivel:</strong>{" "}
            {statusRes.error || "Servidor inacessivel."}
          </div>
        ) : (
          <>
            {anom && Boolean(anom.anomaly_reason) && (
              <div className="alert-banner" style={{ marginBottom: 10 }}>
                <strong>ANOMALY_HALT:</strong> {String(anom.anomaly_reason)} |
                Modulo: {String(anom.current_display_name || anom.current_state_id || "—")} |
                Trilha: {String(anom.nav_trail || "—")}
              </div>
            )}

            <div className="stats-grid">
              <div className="stat-item">
                <div className="stat-label">Estado</div>
                <div className="stat-value">
                  {String(statusData.state || "idle").toUpperCase()}
                </div>
              </div>
              <div className="stat-item">
                <div className="stat-label">Rotina</div>
                <div className="stat-value">{String(run?.routine || "—")}</div>
              </div>
              <div className="stat-item">
                <div className="stat-label">Atividade</div>
                <div className="stat-value">
                  {String(run?.current_activity || run?.current_display_name || "Ocioso")}
                </div>
              </div>
              <div className="stat-item">
                <div className="stat-label">Duracao / Acoes</div>
                <div className="stat-value">
                  {fmtDuration(run?.elapsed_sec)} · {String(run?.total_actions ?? 0)} acoes
                </div>
              </div>
            </div>
          </>
        )}
      </div>

      <div className="two-col">
        <div className="card">
          <div className="card-header">
            <h3>Runs (24h)</h3>
            <span className="muted">{runs.length} registros</span>
          </div>
          {runs.length === 0 ? (
            <div className="muted">Nenhuma run registrada nas ultimas 24h.</div>
          ) : (
            runs.map((r, idx) => (
              <div key={String(r.run_id || idx)} className="run-row">
                <div className="run-top">
                  <span>
                    {fmtTime(r.started_iso)} · {String(r.routine || "—")}
                  </span>
                  <span className="muted">
                    {String(r.effective_status || r.status || "—")}
                  </span>
                </div>
                <div className="muted">
                  Duracao: {fmtDuration(r.elapsed_sec)} · Fast Path:{" "}
                  {Number(r.fast_path_pct || 0).toFixed(1)}% · Verify:{" "}
                  {String(r.verify_retries ?? 0)}r / {String(r.verify_failures ?? 0)}f
                </div>
              </div>
            ))
          )}
        </div>

        <div className="card">
          <div className="card-header">
            <h3>Timeline (24h)</h3>
            <div className="toolbar-group">
              <button
                className={`btn btn-sm btn-ghost btn-filter ${!alertsOnly ? "active" : ""}`}
                onClick={() => setAlertsOnly(false)}
              >
                Tudo
              </button>
              <button
                className={`btn btn-sm btn-ghost btn-filter ${alertsOnly ? "active" : ""}`}
                onClick={() => setAlertsOnly(true)}
              >
                Apenas Alertas
              </button>
            </div>
          </div>
          {filteredEvents.length === 0 ? (
            <div className="muted">Nenhum evento correspondente nas ultimas 24h.</div>
          ) : (
            <ul className="tl-list">
              {filteredEvents.map((e, idx) => {
                const isAlert =
                  e.event === "anomaly_halt" ||
                  (typeof e.reason === "string" &&
                    e.reason.length > 0 &&
                    e.reason.toLowerCase() !== "success");
                return (
                  <li key={String(e.id || idx)} className={`tl-item ${isAlert ? "alert" : ""}`}>
                    <span className="tl-time">{fmtTime(e.timestamp)}</span>
                    <span>{String(e.activity || e.display_name || e.event || "—")}</span>
                  </li>
                );
              })}
            </ul>
          )}
        </div>
      </div>
    </div>
  );
};
