import React, { useCallback, useEffect, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { AnomalyItem, RunAuditPayload } from "../types";

interface AuditTabProps {
  active: boolean;
  reloadSignal: number;
}

export const AuditTab: React.FC<AuditTabProps> = ({ active, reloadSignal }) => {
  const [payload, setPayload] = useState<RunAuditPayload | null>(null);
  const [anomalies, setAnomalies] = useState<AnomalyItem[]>([]);
  const [lobbyEntrySrc, setLobbyEntrySrc] = useState<string | null>(null);
  const [lobbyExitSrc, setLobbyExitSrc] = useState<string | null>(null);
  const [lightbox, setLightbox] = useState<{ title: string; src: string } | null>(null);
  const [error, setError] = useState<string | null>(null);

  const loadAll = useCallback(async () => {
    setError(null);
    try {
      const [auditRes, anomRes] = await Promise.all([
        invoke<RunAuditPayload>("load_run_audit"),
        invoke<AnomalyItem[]>("list_recent_anomalies"),
      ]);
      setPayload(auditRes);
      setAnomalies(anomRes);

      if (auditRes.has_lobby_entry) {
        invoke<string>("read_debug_image", { relPath: "debug/last_run/lobby_entry.png" })
          .then(setLobbyEntrySrc)
          .catch(() => setLobbyEntrySrc(null));
      } else {
        setLobbyEntrySrc(null);
      }

      if (auditRes.has_lobby_exit) {
        invoke<string>("read_debug_image", { relPath: "debug/last_run/lobby_exit.png" })
          .then(setLobbyExitSrc)
          .catch(() => setLobbyExitSrc(null));
      } else {
        setLobbyExitSrc(null);
      }
    } catch (err) {
      setError(String(err));
    }
  }, []);

  useEffect(() => {
    if (active) {
      loadAll();
    }
  }, [active, reloadSignal, loadAll]);

  const openImage = async (relPath: string, title?: string) => {
    try {
      const src = await invoke<string>("read_debug_image", { relPath });
      setLightbox({ title: title || relPath, src });
    } catch (err) {
      setError(`Nao foi possivel abrir ${relPath}: ${String(err)}`);
    }
  };

  const audit = payload?.audit ?? null;
  const summary = (audit?.summary ?? {}) as Record<string, unknown>;
  const issues = Array.isArray(audit?.issues)
    ? (audit?.issues as Record<string, unknown>[])
    : [];
  const nearMisses = Array.isArray(audit?.near_misses)
    ? (audit?.near_misses as Record<string, unknown>[])
    : [];

  return (
    <div className="scroll-pane">
      <div className="card">
        <div className="card-header">
          <div>
            <h3>Auditoria da Ultima Run</h3>
            <div className="muted">Fonte: debug/last_run/run_audit.json</div>
          </div>
          <button className="btn btn-sm" onClick={loadAll}>
            Recarregar
          </button>
        </div>

        {error && <div className="alert-banner">{error}</div>}

        {!payload?.exists || !audit ? (
          <div className="muted">
            Nenhum run_audit.json encontrado em debug/last_run/. Execute uma rotina primeiro.
          </div>
        ) : (
          <div className="stats-grid">
            <div className="stat-item">
              <div className="stat-label">Rotina</div>
              <div className="stat-value">{String(audit.routine_name || "—")}</div>
            </div>
            <div className="stat-item">
              <div className="stat-label">Motivo Fim</div>
              <div className="stat-value">{String(audit.end_reason || "—")}</div>
            </div>
            <div className="stat-item">
              <div className="stat-label">Duracao</div>
              <div className="stat-value">
                {Math.round(Number(audit.duration_sec || 0))}s
              </div>
            </div>
            <div className="stat-item">
              <div className="stat-label">Has Issues</div>
              <div
                className="stat-value"
                style={{ color: summary.has_issues ? "var(--amber)" : "var(--green)" }}
              >
                {summary.has_issues ? "SIM" : "NAO"}
              </div>
            </div>
            <div className="stat-item">
              <div className="stat-label">Issues / Near Misses</div>
              <div className="stat-value">
                {issues.length} / {nearMisses.length}
              </div>
            </div>
            <div className="stat-item">
              <div className="stat-label">Acoes / Iteracoes</div>
              <div className="stat-value">
                {String(summary.total_actions ?? 0)} / {String(summary.iterations ?? 0)}
              </div>
            </div>
          </div>
        )}
      </div>

      {(lobbyEntrySrc || lobbyExitSrc) && (
        <div className="card">
          <div className="card-header">
            <h3>Comparacao de Lobby (Entrada vs. Saida)</h3>
            <span className="muted">Clique na imagem para ampliar</span>
          </div>
          <div className="two-col">
            <div>
              <div className="muted" style={{ marginBottom: 6 }}>
                lobby_entry.png
              </div>
              {lobbyEntrySrc ? (
                <img
                  className="thumb-img"
                  src={lobbyEntrySrc}
                  alt="Lobby Entry"
                  onClick={() =>
                    setLightbox({ title: "lobby_entry.png", src: lobbyEntrySrc })
                  }
                />
              ) : (
                <div className="muted">Indisponivel</div>
              )}
            </div>
            <div>
              <div className="muted" style={{ marginBottom: 6 }}>
                lobby_exit.png
              </div>
              {lobbyExitSrc ? (
                <img
                  className="thumb-img"
                  src={lobbyExitSrc}
                  alt="Lobby Exit"
                  onClick={() =>
                    setLightbox({ title: "lobby_exit.png", src: lobbyExitSrc })
                  }
                />
              ) : (
                <div className="muted">Indisponivel</div>
              )}
            </div>
          </div>
        </div>
      )}

      <div className="two-col">
        <div className="card">
          <div className="card-header">
            <h3>Issues ({issues.length})</h3>
          </div>
          {issues.length === 0 ? (
            <div className="muted">Nenhuma issue registrada.</div>
          ) : (
            issues.map((is, idx) => {
              const snaps: string[] = [];
              if (Array.isArray(is.snapshots)) {
                for (const s of is.snapshots) snaps.push(String(s));
              }
              if (Array.isArray(is.pre_snapshots)) {
                for (const s of is.pre_snapshots) snaps.push(String(s));
              }
              if (typeof is.post_snapshot === "string" && is.post_snapshot)
                snaps.push(is.post_snapshot);
              if (typeof is.entry_snapshot === "string" && is.entry_snapshot)
                snaps.push(is.entry_snapshot);
              if (typeof is.exit_snapshot === "string" && is.exit_snapshot)
                snaps.push(is.exit_snapshot);
              if (typeof is.anomaly_image === "string" && is.anomaly_image)
                snaps.push(is.anomaly_image);

              return (
                <div key={idx} className="issue-row">
                  <div className="run-top">
                    <span>{String(is.kind || "issue")}</span>
                    <span className="muted">
                      {String(is.state || is.source_state || is.origin_state || "")}
                    </span>
                  </div>
                  <div className="muted">
                    {is.reason ? `Motivo: ${String(is.reason)} · ` : ""}
                    {is.action_idx !== undefined ? `action[${String(is.action_idx)}] · ` : ""}
                    {is.occurrences ? `x${String(is.occurrences)}` : ""}
                  </div>
                  {snaps.length > 0 && (
                    <div className="mini-thumb-row">
                      {snaps.map((p, sIdx) => (
                        <button
                          key={sIdx}
                          className="mini-thumb-btn"
                          onClick={() => openImage(p)}
                        >
                          Ver imagem {sIdx + 1}
                        </button>
                      ))}
                    </div>
                  )}
                </div>
              );
            })
          )}
        </div>

        <div className="card">
          <div className="card-header">
            <h3>Near Misses ({nearMisses.length})</h3>
          </div>
          {nearMisses.length === 0 ? (
            <div className="muted">Nenhum near miss registrado.</div>
          ) : (
            nearMisses.map((nm, idx) => (
              <div key={idx} className="issue-row">
                <div className="run-top">
                  <span>{String(nm.template || "—")}</span>
                  <span className="muted">
                    {Number(nm.peak_conf || 0).toFixed(3)} /{" "}
                    {Number(nm.threshold || 0).toFixed(2)}
                  </span>
                </div>
                <div className="muted">
                  Estado: {String(nm.state || "—")} · action[{String(nm.action_idx ?? -1)}] · x
                  {String(nm.occurrences ?? 1)}
                </div>
                {typeof nm.snapshot === "string" && nm.snapshot && (
                  <div className="mini-thumb-row">
                    <button
                      className="mini-thumb-btn"
                      onClick={() => openImage(String(nm.snapshot))}
                    >
                      Ver snapshot
                    </button>
                  </div>
                )}
              </div>
            ))
          )}
        </div>
      </div>

      <div className="card">
        <div className="card-header">
          <h3>Incidentes Recentes (anomalies / crash_dump)</h3>
          <span className="muted">{anomalies.length} itens</span>
        </div>
        {anomalies.length === 0 ? (
          <div className="muted">Nenhum incidente recente encontrado em debug/.</div>
        ) : (
          anomalies.map((item, idx) => (
            <div key={idx} className="run-row">
              <div className="run-top">
                <span>
                  [{item.kind}] {item.name}
                </span>
                {item.is_image ? (
                  <button
                    className="mini-thumb-btn"
                    onClick={() => openImage(item.rel_path, item.name)}
                  >
                    Visualizar PNG
                  </button>
                ) : (
                  <span className="muted">{item.rel_path}</span>
                )}
              </div>
            </div>
          ))
        )}
      </div>

      {lightbox && (
        <div className="lightbox-backdrop" onClick={() => setLightbox(null)}>
          <div className="lightbox-content" onClick={(e) => e.stopPropagation()}>
            <div className="card-header" style={{ marginBottom: 4 }}>
              <h3>{lightbox.title}</h3>
              <button className="btn btn-sm" onClick={() => setLightbox(null)}>
                Fechar
              </button>
            </div>
            <img src={lightbox.src} alt={lightbox.title} />
          </div>
        </div>
      )}
    </div>
  );
};
