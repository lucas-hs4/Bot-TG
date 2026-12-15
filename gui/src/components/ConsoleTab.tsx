import React, { useEffect, useMemo, useRef, useState } from "react";
import { LogEntry } from "../types";

type LogFilter = "all" | "info" | "warn_error";

interface ConsoleTabProps {
  logs: LogEntry[];
  isRunning: boolean;
  onTakeScreenshot: (customName?: string) => void;
  onOpenDebugFolder: () => void;
  onOpenLatestLog: () => void;
  onClearLogs: () => void;
}

export const ConsoleTab: React.FC<ConsoleTabProps> = ({
  logs,
  isRunning,
  onTakeScreenshot,
  onOpenDebugFolder,
  onOpenLatestLog,
  onClearLogs,
}) => {
  const [shotName, setShotName] = useState("");
  const [autoScroll, setAutoScroll] = useState(true);
  const [filter, setFilter] = useState<LogFilter>("all");
  const logBoxRef = useRef<HTMLDivElement | null>(null);

  const counts = useMemo(() => {
    let info = 0;
    let warnErr = 0;
    for (const l of logs) {
      if (l.level === "info" || l.level === "gui") info++;
      if (l.level === "warn" || l.level === "error") warnErr++;
    }
    return { all: logs.length, info, warnErr };
  }, [logs]);

  const visibleLogs = useMemo(() => {
    if (filter === "all") return logs;
    if (filter === "info") {
      return logs.filter((l) => l.level === "info" || l.level === "gui");
    }
    return logs.filter((l) => l.level === "warn" || l.level === "error");
  }, [logs, filter]);

  useEffect(() => {
    const el = logBoxRef.current;
    if (!el || !autoScroll) return;
    el.scrollTop = el.scrollHeight;
  }, [visibleLogs, autoScroll]);

  return (
    <div className="console-wrapper">
      <div className="toolbar">
        <div className="toolbar-group">
          <button
            className="btn btn-sm"
            disabled={isRunning}
            onClick={() => onTakeScreenshot(undefined)}
          >
            Tirar Screenshot
          </button>
          <input
            className="text-input"
            style={{ width: 160 }}
            placeholder="nome_da_tela"
            value={shotName}
            onChange={(e) => setShotName(e.target.value)}
            onKeyDown={(e) => {
              if (e.key === "Enter" && !isRunning && shotName.trim()) {
                onTakeScreenshot(shotName);
              }
            }}
          />
          <button
            className="btn btn-sm"
            disabled={isRunning || !shotName.trim()}
            onClick={() => onTakeScreenshot(shotName)}
          >
            Screenshot c/ Nome
          </button>
          <button className="btn btn-sm btn-ghost" onClick={onOpenDebugFolder}>
            Pasta Debug
          </button>
          <button className="btn btn-sm btn-ghost" onClick={onOpenLatestLog}>
            Abrir Log
          </button>
          <button className="btn btn-sm btn-ghost" onClick={onClearLogs}>
            Limpar Log
          </button>
        </div>

        <div className="toolbar-group">
          <button
            className={`btn btn-sm btn-ghost btn-filter ${filter === "all" ? "active" : ""}`}
            onClick={() => setFilter("all")}
          >
            Todos ({counts.all})
          </button>
          <button
            className={`btn btn-sm btn-ghost btn-filter ${filter === "info" ? "active" : ""}`}
            onClick={() => setFilter("info")}
          >
            Info ({counts.info})
          </button>
          <button
            className={`btn btn-sm btn-ghost btn-filter ${filter === "warn_error" ? "active" : ""}`}
            onClick={() => setFilter("warn_error")}
          >
            Warn/Error ({counts.warnErr})
          </button>
          <label className="checkbox-label">
            <input
              type="checkbox"
              checked={autoScroll}
              onChange={(e) => setAutoScroll(e.target.checked)}
            />
            Auto-scroll
          </label>
        </div>
      </div>

      <div className="log-box" ref={logBoxRef}>
        {visibleLogs.length === 0 ? (
          <div className="muted">Nenhum log para exibir no filtro atual.</div>
        ) : (
          visibleLogs.map((entry) => (
            <div key={entry.id} className={`log-line ${entry.level}`}>
              {entry.text}
            </div>
          ))
        )}
      </div>
    </div>
  );
};
