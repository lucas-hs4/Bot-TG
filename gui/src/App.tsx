import { useCallback, useEffect, useRef, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import { listen } from "@tauri-apps/api/event";
import { AuditTab } from "./components/AuditTab";
import { CombatTab } from "./components/CombatTab";
import { ConsoleTab } from "./components/ConsoleTab";
import { MonitorTab } from "./components/MonitorTab";
import {
  AdbStatus,
  BotExitPayload,
  BotUiStatus,
  LogEntry,
  LogLevel,
  ROUTINE_OPTIONS,
  TabId,
} from "./types";

function detectLogLevel(line: string): LogLevel {
  if (line.startsWith("[GUI]")) return "gui";
  if (line.includes("[ERROR]")) return "error";
  if (line.includes("[WARN]")) return "warn";
  if (line.includes("[DEBUG]")) return "debug";
  return "info";
}

function playWarningBeep() {
  try {
    const AudioCtx = window.AudioContext || (window as unknown as { webkitAudioContext: typeof AudioContext }).webkitAudioContext;
    if (!AudioCtx) return;
    const ctx = new AudioCtx();
    const osc = ctx.createOscillator();
    const gain = ctx.createGain();
    osc.type = "triangle";
    osc.frequency.value = 660;
    gain.gain.value = 0.08;
    osc.connect(gain);
    gain.connect(ctx.destination);
    osc.start();
    osc.stop(ctx.currentTime + 0.18);
  } catch {
    // Ignore audio errors when autoplay is blocked
  }
}

export default function App() {
  const [selectedRoutine, setSelectedRoutine] = useState<string>("full_run");
  const [debugMode, setDebugMode] = useState<boolean>(false);
  const [activeTab, setActiveTab] = useState<TabId>("console");
  const [uiStatus, setUiStatus] = useState<BotUiStatus>("idle");
  const [activeRoutineLabel, setActiveRoutineLabel] = useState<string>("");
  const [logs, setLogs] = useState<LogEntry[]>([
    {
      id: 1,
      text: "[GUI] Interface Tauri v2 iniciada. Pronta para executar comandos.",
      level: "gui",
    },
  ]);
  const [adbStatus, setAdbStatus] = useState<AdbStatus>({
    connected: false,
    device_id: "",
    message: "Verificando ADB...",
  });
  const [auditReloadSignal, setAuditReloadSignal] = useState<number>(0);

  const nextLogId = useRef<number>(2);

  const appendLog = useCallback((text: string) => {
    const id = nextLogId.current++;
    const level = detectLogLevel(text);
    setLogs((prev) => [...prev, { id, text, level }]);
  }, []);

  const refreshAdb = useCallback(async () => {
    try {
      const res = await invoke<AdbStatus>("check_adb_status");
      setAdbStatus(res);
    } catch {
      setAdbStatus({
        connected: false,
        device_id: "",
        message: "Erro ao verificar ADB",
      });
    }
  }, []);

  useEffect(() => {
    refreshAdb();
    const timer = window.setInterval(() => {
      if (!document.hidden) {
        refreshAdb();
      }
    }, 5000);
    return () => window.clearInterval(timer);
  }, [refreshAdb]);

  useEffect(() => {
    let unlistenLog: (() => void) | undefined;
    let unlistenExit: (() => void) | undefined;

    listen<string>("bot-log", (event) => {
      appendLog(event.payload);
    }).then((fn) => {
      unlistenLog = fn;
    });

    listen<BotExitPayload>("bot-exit", (event) => {
      const { exit_code, manual_stop } = event.payload;
      setAuditReloadSignal((n) => n + 1);

      if (manual_stop) {
        setUiStatus("stopped");
        appendLog("[GUI] Execucao interrompida pelo usuario.");
        return;
      }

      if (exit_code === 2) {
        playWarningBeep();
        setUiStatus("anomaly");
        appendLog(
          "[GUI] *** ANOMALY_HALT (codigo 2): Bot parou em tela rara/popup desconhecido! Print salvo em debug/anomalies/ e caixa-preta em debug/crash_dump/. ***"
        );
        return;
      }

      if (exit_code !== 0) {
        setUiStatus("error");
        appendLog(`[GUI] Processo finalizado com erro (codigo: ${exit_code}).`);
        return;
      }

      setUiStatus("idle");
      appendLog("[GUI] Finalizado (codigo: 0).");
    }).then((fn) => {
      unlistenExit = fn;
    });

    return () => {
      if (unlistenLog) unlistenLog();
      if (unlistenExit) unlistenExit();
    };
  }, [appendLog]);

  const isRunning = uiStatus === "running" || uiStatus === "stopping";

  const handleStart = async () => {
    const opt = ROUTINE_OPTIONS.find((r) => r.id === selectedRoutine);
    const shortName = opt ? opt.shortName : selectedRoutine;
    try {
      setActiveRoutineLabel(shortName);
      setUiStatus("running");
      await invoke("start_routine", {
        routine: selectedRoutine,
        debug: debugMode,
      });
    } catch (err) {
      setUiStatus("error");
      appendLog(`[GUI] Erro ao iniciar: ${String(err)}`);
    }
  };

  const handleStop = async () => {
    if (uiStatus !== "running") return;
    setUiStatus("stopping");
    try {
      await invoke("stop_routine");
    } catch (err) {
      appendLog(`[GUI] Erro ao parar: ${String(err)}`);
    }
  };

  const handleScreenshot = async (customName?: string) => {
    try {
      setActiveRoutineLabel("Screenshot");
      setUiStatus("running");
      await invoke<string>("take_screenshot", {
        customName: customName ?? null,
      });
    } catch (err) {
      setUiStatus("idle");
      appendLog(`[GUI] Erro ao tirar screenshot: ${String(err)}`);
    }
  };

  const handleOpenDebug = async () => {
    try {
      await invoke("open_debug_folder");
    } catch (err) {
      appendLog(`[GUI] Erro ao abrir pasta debug: ${String(err)}`);
    }
  };

  const handleOpenLog = async () => {
    try {
      await invoke("open_latest_log");
    } catch (err) {
      appendLog(`[GUI] ${String(err)}`);
    }
  };

  const statusText = (() => {
    switch (uiStatus) {
      case "running":
        return `Rodando (${activeRoutineLabel || "..."})`;
      case "stopping":
        return "Parando...";
      case "anomaly":
        return "Parado (Tela Rara)";
      case "error":
        return "Parado (Erro)";
      case "stopped":
        return "Interrompido";
      default:
        return "Parado";
    }
  })();

  return (
    <div className="app-shell">
      <header className="topbar">
        <div className="topbar-left">
          <select
            className="select-routine"
            value={selectedRoutine}
            disabled={isRunning}
            onChange={(e) => setSelectedRoutine(e.target.value)}
          >
            {ROUTINE_OPTIONS.map((opt) => (
              <option key={opt.id} value={opt.id}>
                {opt.label}
              </option>
            ))}
          </select>

          <button
            className="btn btn-primary"
            disabled={isRunning}
            onClick={handleStart}
          >
            Iniciar
          </button>

          <button
            className="btn btn-danger"
            disabled={uiStatus !== "running"}
            onClick={handleStop}
          >
            Parar
          </button>

          <label className="checkbox-label">
            <input
              type="checkbox"
              checked={debugMode}
              disabled={isRunning}
              onChange={(e) => setDebugMode(e.target.checked)}
            />
            Debug (--debug)
          </label>
        </div>

        <div className="topbar-right">
          <div className={`status-pill ${uiStatus}`}>
            <span className="status-dot" />
            <span>Status: {statusText}</span>
          </div>

          <button
            className={`adb-pill ${adbStatus.connected ? "connected" : "offline"}`}
            title={adbStatus.message}
            onClick={refreshAdb}
          >
            ADB: {adbStatus.connected ? "Conectado" : "Offline"}
          </button>
        </div>
      </header>

      <nav className="tabs-bar">
        <button
          className={`tab-btn ${activeTab === "console" ? "active" : ""}`}
          onClick={() => setActiveTab("console")}
        >
          Console
        </button>
        <button
          className={`tab-btn ${activeTab === "monitor" ? "active" : ""}`}
          onClick={() => setActiveTab("monitor")}
        >
          Monitoramento
        </button>
        <button
          className={`tab-btn ${activeTab === "audit" ? "active" : ""}`}
          onClick={() => setActiveTab("audit")}
        >
          Última Run / Auditoria
        </button>
        <button
          className={`tab-btn ${activeTab === "combat" ? "active" : ""}`}
          onClick={() => setActiveTab("combat")}
        >
          Combate / Modos
        </button>
      </nav>

      <main className="main-content">
        {activeTab === "console" && (
          <ConsoleTab
            logs={logs}
            isRunning={isRunning}
            onTakeScreenshot={handleScreenshot}
            onOpenDebugFolder={handleOpenDebug}
            onOpenLatestLog={handleOpenLog}
            onClearLogs={() => setLogs([])}
          />
        )}
        {activeTab === "monitor" && (
          <MonitorTab active={activeTab === "monitor"} botRunning={isRunning} />
        )}
        {activeTab === "audit" && (
          <AuditTab
            active={activeTab === "audit"}
            reloadSignal={auditReloadSignal}
          />
        )}
        {activeTab === "combat" && (
          <CombatTab
            active={activeTab === "combat"}
            isRunning={isRunning}
            adbConnected={adbStatus.connected}
            debugEnabled={debugMode}
            onBattleStarted={(label) => {
              setActiveRoutineLabel(label);
              setUiStatus("running");
            }}
            onOpenConsole={() => setActiveTab("console")}
          />
        )}
      </main>
    </div>
  );
}
