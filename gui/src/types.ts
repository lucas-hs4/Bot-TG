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

export type TabId = "console" | "monitor" | "audit" | "combat";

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

export interface CombatModeTeamRules {
  main_slots: number;
  reinforcement_slots: number;
  team_count: number;
  unique_across_teams: boolean;
  allowed_base_attributes: string[];
  flex_attributes: string[];
  max_flex_units: number;
  supports_faction_filter: boolean;
  supports_required_chars: boolean;
}

export interface CombatModeProfile {
  id: string;
  name: string;
  display_name_pt: string;
  objective: string;
  execution_mode: string;
  combat_planner_enabled: boolean;
  turn_limit: number | null;
  team_rules: CombatModeTeamRules;
}

export interface SuggestedCharacter {
  id: number;
  name: string;
  attribute: string;
}

export interface TeamCandidateJson {
  main_characters: SuggestedCharacter[];
  reinforcement: SuggestedCharacter | null;
  supreme_skill_id: string;
  win_rate: number;
  wins: number;
  rollouts: number;
  avg_allies_alive: number;
  avg_turns_to_end: number;
  rationale: string;
}

export interface SuggestTeamResultJson {
  mode_id: string;
  objective: string;
  enemy_source?: string;
  pool_size: number;
  candidates_evaluated: number;
  elapsed_ms: number;
  recommendations: TeamCandidateJson[];
  multi_team_solution: TeamCandidateJson[];
}

export interface ArenaOpponentJson {
  slot: number;
  pc: number;
}

export interface ReadScreenResultJson {
  ok: boolean;
  screen_type:
    | "formation_screen"
    | "stage_enemy_details"
    | "arena_enemy_details"
    | "arena_select_opponent"
    | "battle_active"
    | "unknown";
  suggested_mode: string;
  detected_faction: string;
  special_rules_text: string;
  is_arena_formation: boolean;
  assistants_locked: boolean;
  our_pc: number | null;
  enemy_total_pc: number | null;
  enemy_count: number;
  attribute: string;
  atk: number | null;
  def: number | null;
  hp: number | null;
  enemy_attributes: string[];
  opponents: ArenaOpponentJson[];
  wave_current: number;
  wave_total: number;
  enemies_alive: number;
  hand_summary: string;
  message: string;
}

export interface CombatMemoryExpensiveError {
  session_id: string;
  mode_id: string;
  stage_label: string;
  initial_win_rate: number;
  outcome: string;
  reason: string;
}

export interface CombatMemoryMatchup {
  mode_id: string;
  ally_team_key: string;
  enemy_team_key: string;
  games: number;
  wins: number;
  losses: number;
  actual_win_rate: number | null;
  avg_predicted_win_rate: number | null;
}

export interface CombatMemoryReportJson {
  total_sessions: number;
  wins: number;
  losses: number;
  other: number;
  actual_win_rate: number | null;
  avg_predicted_win_rate: number | null;
  brier_score: number | null;
  expensive_errors: CombatMemoryExpensiveError[];
  matchups: CombatMemoryMatchup[];
}

export interface CombatMemoryPayload {
  db_exists: boolean;
  report: CombatMemoryReportJson | null;
  ingest_output: string | null;
}
