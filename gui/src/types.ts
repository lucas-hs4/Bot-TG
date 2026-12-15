export interface RoutineOption {
  id: string;
  label: string;
  shortName: string;
}

export const ROUTINE_OPTIONS: RoutineOption[] = [
  { id: "full_run", label: "Run Completa", shortName: "Completa" },
  { id: "dailies", label: "Run Dailies", shortName: "Dailies" },
  { id: "dailies_combat", label: "Run Combate", shortName: "Combate" },
];

export type TabId = "console" | "monitor" | "audit";

export type BotUiStatus =
  | "idle"
  | "running"
  | "stopping"
  | "anomaly"
  | "error"
  | "stopped";

export type LogLevel = "error" | "warn" | "info" | "debug" | "gui";

export interface LogEntry {
  id: number;
  text: string;
  level: LogLevel;
}

export interface BotExitPayload {
  exit_code: number;
  manual_stop: boolean;
}

export interface AdbStatus {
  connected: boolean;
  device_id: string;
  message: string;
}

export interface MonitorResponse<T = Record<string, unknown>> {
  ok: boolean;
  base_url: string | null;
  data: T | null;
  error: string | null;
}

export interface RunAuditPayload {
  exists: boolean;
  audit: Record<string, unknown> | null;
  has_lobby_entry: boolean;
  has_lobby_exit: boolean;
}

export interface AnomalyItem {
  kind: "anomaly" | "crash_dump" | string;
  name: string;
  rel_path: string;
  modified_epoch: number;
  is_image: boolean;
}
