import { useCallback, useEffect, useMemo, useState } from "react";
import { invoke } from "@tauri-apps/api/core";
import {
  CombatMemoryPayload,
  CombatModeProfile,
  ReadScreenResultJson,
  SuggestTeamResultJson,
  TeamCandidateJson,
} from "../types";

interface CombatTabProps {
  active: boolean;
  isRunning: boolean;
  adbConnected: boolean;
  debugEnabled: boolean;
  onBattleStarted: (label: string) => void;
  onOpenConsole: () => void;
}

const ATTR_SHORT: Record<string, string> = {
  strength: "FOR",
  skill: "HAB",
  speed: "VEL",
  psyche: "PSI",
  wit: "INT",
  dst: "DES",
};

function formatAttr(attr: string): string {
  return ATTR_SHORT[attr.toLowerCase()] ?? attr.toUpperCase();
}

export function CombatTab({
  active,
  isRunning,
  adbConnected,
  debugEnabled,
  onBattleStarted,
  onOpenConsole,
}: CombatTabProps) {
  const [modes, setModes] = useState<CombatModeProfile[]>([]);
  const [modesError, setModesError] = useState<string>("");
  const [selectedModeId, setSelectedModeId] = useState<string>("");

  const [enemies, setEnemies] = useState<string>("");
  const [faction, setFaction] = useState<string>("");
  const [requireChars, setRequireChars] = useState<string>("");
  const [teamSlot, setTeamSlot] = useState<number>(0);
  const [objective, setObjective] = useState<string>("default");
  const [rollouts, setRollouts] = useState<number>(100);
  const [stageLabel, setStageLabel] = useState<string>("");
  const [dryRun, setDryRun] = useState<boolean>(true);

  const [suggestLoading, setSuggestLoading] = useState<boolean>(false);
  const [suggestError, setSuggestError] = useState<string>("");
  const [suggestResult, setSuggestResult] = useState<SuggestTeamResultJson | null>(null);

  const [readLoading, setReadLoading] = useState<boolean>(false);
  const [readError, setReadError] = useState<string>("");
  const [screenRead, setScreenRead] = useState<ReadScreenResultJson | null>(null);
  const [enemyPcOverride, setEnemyPcOverride] = useState<number | null>(null);
  const [enemyStatsOverride, setEnemyStatsOverride] = useState<string | null>(null);
  const [enemyAttrsOverride, setEnemyAttrsOverride] = useState<string | null>(null);

  const [battleError, setBattleError] = useState<string>("");

  const [memoryOpen, setMemoryOpen] = useState<boolean>(false);
  const [memoryLoading, setMemoryLoading] = useState<boolean>(false);
  const [memoryError, setMemoryError] = useState<string>("");
  const [memoryData, setMemoryData] = useState<CombatMemoryPayload | null>(null);

  useEffect(() => {
    invoke<CombatModeProfile[]>("load_combat_modes")
      .then((list) => {
        setModes(list);
        if (list.length > 0) {
          setSelectedModeId((prev) => prev || list[0].id);
        }
      })
      .catch((err) => setModesError(String(err)));
  }, []);

  const currentMode = useMemo(
    () => modes.find((m) => m.id === selectedModeId) ?? null,
    [modes, selectedModeId]
  );

  const handleLoadMemory = useCallback(
    async (ingestFirst: boolean) => {
      setMemoryLoading(true);
      setMemoryError("");
      try {
        const res = await invoke<CombatMemoryPayload>("load_combat_memory_report", {
          ingestFirst,
          modeFilter: null,
        });
        setMemoryData(res);
      } catch (err) {
        setMemoryError(String(err));
      } finally {
        setMemoryLoading(false);
      }
    },
    []
  );

  useEffect(() => {
    if (active && memoryOpen && !memoryData && !memoryLoading) {
      handleLoadMemory(false);
    }
  }, [active, memoryOpen, memoryData, memoryLoading, handleLoadMemory]);

  const handleReadScreen = async () => {
    setReadLoading(true);
    setReadError("");
    try {
      const res = await invoke<ReadScreenResultJson>("read_current_screen");
      setScreenRead(res);

      if (res.suggested_mode && modes.some((m) => m.id === res.suggested_mode)) {
        setSelectedModeId(res.suggested_mode);
      }
      if (res.detected_faction) {
        setFaction(res.detected_faction);
      }

      if (res.screen_type === "stage_enemy_details") {
        setEnemyPcOverride(res.enemy_total_pc ?? null);
        if (res.hp && res.atk && res.def) {
          setEnemyStatsOverride(`${res.hp},${res.atk},${res.def}`);
        } else {
          setEnemyStatsOverride(null);
        }
        if (res.attribute && res.attribute !== "unknown") {
          setEnemyAttrsOverride(res.attribute);
          setEnemies(res.attribute);
        } else {
          setEnemyAttrsOverride(null);
        }
      } else if (res.screen_type === "arena_enemy_details") {
        setEnemyPcOverride(res.enemy_total_pc ?? null);
        setEnemyStatsOverride(null);
        if (res.enemy_attributes.length > 0) {
          const csv = res.enemy_attributes.join(",");
          setEnemyAttrsOverride(csv);
          setEnemies(csv);
        } else {
          setEnemyAttrsOverride(null);
        }
      } else if (res.screen_type === "formation_screen") {
        setEnemyPcOverride(res.enemy_total_pc ?? null);
        setEnemyStatsOverride(null);
        setEnemyAttrsOverride(null);
      } else if (res.screen_type === "arena_select_opponent") {
        setEnemyStatsOverride(null);
        setEnemyAttrsOverride(null);
        if (res.opponents.length > 0) {
          setEnemyPcOverride(res.opponents[0].pc);
        }
      }
    } catch (err) {
      setReadError(String(err));
    } finally {
      setReadLoading(false);
    }
  };

  const handleClearScreenRead = () => {
    setScreenRead(null);
    setReadError("");
    setEnemyPcOverride(null);
    setEnemyStatsOverride(null);
    setEnemyAttrsOverride(null);
  };

  const handleSuggestTeam = async () => {
    if (!selectedModeId) return;
    setSuggestLoading(true);
    setSuggestError("");
    try {
      const res = await invoke<SuggestTeamResultJson>("run_suggest_team", {
        params: {
          mode_id: selectedModeId,
          enemies: enemies.trim() || null,
          faction: currentMode?.team_rules.supports_faction_filter ? faction.trim() || null : null,
          require_chars: currentMode?.team_rules.supports_required_chars
            ? requireChars.trim() || null
            : null,
          objective: objective === "default" ? null : objective,
          rollouts,
          top: 3,
          enemy_pc: enemyPcOverride,
          enemy_stats: enemyStatsOverride,
          enemy_attrs: enemyAttrsOverride,
        },
      });
      setSuggestResult(res);
    } catch (err) {
      setSuggestError(String(err));
    } finally {
      setSuggestLoading(false);
    }
  };

  const handleStartTacticalBattle = async () => {
    if (!selectedModeId) return;
    setBattleError("");
    try {
      await invoke("start_tactical_battle", {
        params: {
          mode_id: selectedModeId,
          team_slot: teamSlot > 0 ? teamSlot : null,
          objective: objective === "default" ? null : objective,
          rollouts: Math.max(rollouts, 100),
          stage_label: stageLabel.trim() || null,
          dry_run: dryRun,
          debug: debugEnabled,
        },
      });
      onBattleStarted(dryRun ? "Tática (Dry-Run)" : "Batalha Tática");
      onOpenConsole();
    } catch (err) {
      setBattleError(String(err));
    }
  };

  const renderCandidateCard = (cand: TeamCandidateJson, title: string, key: string) => (
    <div key={key} className="combat-cand-card">
      <div className="combat-cand-header">
        <span className="combat-cand-title">{title}</span>
        <span className="combat-win-badge">
          MC {(cand.win_rate * 100).toFixed(0)}% ({cand.wins}/{cand.rollouts})
        </span>
      </div>
      <div className="combat-char-list">
        {cand.main_characters.map((ch) => (
          <span key={ch.id} className={`combat-char-chip attr-${ch.attribute}`}>
            <strong className="combat-attr-tag">{formatAttr(ch.attribute)}</strong>
            {ch.name} <span className="combat-char-id">#{ch.id}</span>
          </span>
        ))}
      </div>
      <div className="combat-cand-meta">
        {cand.reinforcement && (
          <span>
            <strong>Reforço:</strong> {cand.reinforcement.name} ({formatAttr(cand.reinforcement.attribute)})
          </span>
        )}
        <span>
          <strong>Suprema:</strong> {cand.supreme_skill_id}
        </span>
        <span>
          <strong>Média:</strong> {cand.avg_allies_alive.toFixed(1)} vivos · {cand.avg_turns_to_end.toFixed(1)} turnos
        </span>
      </div>
    </div>
  );

  return (
    <div className="combat-tab">
      {modesError && <div className="combat-error">{modesError}</div>}

      <section className="combat-section">
        <div className="combat-mode-row">
          <div className="combat-field combat-mode-select">
            <label>Modo de Jogo (modes.json)</label>
            <select
              className="routine-select"
              value={selectedModeId}
              onChange={(e) => setSelectedModeId(e.target.value)}
            >
              {modes.map((m) => (
                <option key={m.id} value={m.id}>
                  {m.display_name_pt}
                </option>
              ))}
            </select>
          </div>

          {currentMode && (
            <div className="combat-pills">
              <span className="combat-pill">{currentMode.objective}</span>
              <span className="combat-pill">{currentMode.execution_mode}</span>
              <span className="combat-pill">
                {currentMode.team_rules.team_count > 1
                  ? `${currentMode.team_rules.team_count} times únicos`
                  : `${currentMode.team_rules.main_slots}+${currentMode.team_rules.reinforcement_slots}`}
              </span>
              {currentMode.team_rules.allowed_base_attributes.length > 0 && (
                <span className="combat-pill accent">
                  Base: {currentMode.team_rules.allowed_base_attributes.map(formatAttr).join("/")}
                  {currentMode.team_rules.max_flex_units >= 0
                    ? ` · máx ${currentMode.team_rules.max_flex_units} flex`
                    : ""}
                </span>
              )}
            </div>
          )}
        </div>

        <div className="combat-grid">
          <div className="combat-field">
            <label>Inimigos (atributos ou IDs)</label>
            <input
              type="text"
              placeholder="ex.: speed,speed,strength,wit"
              value={enemies}
              onChange={(e) => setEnemies(e.target.value)}
            />
          </div>

          <div className="combat-field">
            <label>Time da conta (--team)</label>
            <select
              className="routine-select"
              value={teamSlot}
              onChange={(e) => setTeamSlot(Number(e.target.value))}
            >
              <option value={0}>Auto / Nenhum</option>
              <option value={1}>Time 1</option>
              <option value={2}>Time 2</option>
              <option value={3}>Time 3</option>
              <option value={4}>Time 4</option>
              <option value={5}>Time 5</option>
            </select>
          </div>

          <div className="combat-field">
            <label>Objetivo</label>
            <select
              className="routine-select"
              value={objective}
              onChange={(e) => setObjective(e.target.value)}
            >
              <option value="default">Padrão do Modo</option>
              <option value="win">Vencer e Sobreviver</option>
              <option value="stars">3 Estrelas</option>
              <option value="nuke">Maior Golpe Único</option>
            </select>
          </div>

          <div className="combat-field">
            <label>Rollouts MC</label>
            <input
              type="number"
              min={0}
              max={1000}
              step={20}
              value={rollouts}
              onChange={(e) => setRollouts(Math.max(0, Number(e.target.value) || 0))}
            />
          </div>

          <div className="combat-field">
            <label>Rótulo da Fase (opcional)</label>
            <input
              type="text"
              placeholder="ex.: andar_41"
              value={stageLabel}
              onChange={(e) => setStageLabel(e.target.value)}
            />
          </div>

          {currentMode?.team_rules.supports_faction_filter && (
            <div className="combat-field">
              <label>Facção</label>
              <input
                type="text"
                placeholder="ex.: aogiri, anteiku, ccg"
                value={faction}
                onChange={(e) => setFaction(e.target.value)}
              />
            </div>
          )}

          {currentMode?.team_rules.supports_required_chars && (
            <div className="combat-field">
              <label>Personagens Obrigatórios (IDs)</label>
              <input
                type="text"
                placeholder="ex.: 1001,1164"
                value={requireChars}
                onChange={(e) => setRequireChars(e.target.value)}
              />
            </div>
          )}
        </div>

        <div className="combat-actions-row">
          <label className="checkbox-label">
            <input
              type="checkbox"
              checked={dryRun}
              onChange={(e) => setDryRun(e.target.checked)}
            />
            Dry-Run (só planejar, sem clicar no ADB)
          </label>

          <div className="combat-buttons">
            <button
              className="btn btn-secondary"
              disabled={readLoading || !adbConnected}
              title={
                !adbConnected
                  ? "Conecte o emulador ADB para ler a tela atual"
                  : "Lê a tela atual de preparação (Escalação, Detalhes ou Arena) via ADB"
              }
              onClick={handleReadScreen}
            >
              {readLoading ? "Lendo..." : "Ler Tela Atual (ADB)"}
            </button>

            {screenRead && (
              <button
                className="btn btn-secondary"
                onClick={handleClearScreenRead}
              >
                Limpar leitura
              </button>
            )}

            <button
              className="btn btn-primary"
              disabled={suggestLoading || !selectedModeId}
              onClick={handleSuggestTeam}
            >
              {suggestLoading ? "Calculando..." : "Sugerir Time(s)"}
            </button>

            <button
              className="btn btn-secondary"
              disabled={isRunning || !adbConnected || !selectedModeId}
              title={
                !adbConnected
                  ? "Conecte o emulador ADB para executar batalha ao vivo"
                  : dryRun
                  ? "Modo seguro: apenas planeja e exibe coordenadas no Console"
                  : "Executa jogadas táticas ao vivo no emulador"
              }
              onClick={handleStartTacticalBattle}
            >
              {dryRun ? "Testar Batalha (Dry-Run)" : "Executar Batalha Tática"}
            </button>
          </div>
        </div>

        {(selectedModeId === "arena" || selectedModeId.startsWith("arena_atributo_")) && (
          <div className="combat-muted" style={{ marginTop: 6, fontSize: 12 }}>
            Nota: O combate na Arena é 100% automático no jogo (foco em contra-pick de atributos e PC).
          </div>
        )}

        {readError && <div className="combat-error">{readError}</div>}
        {suggestError && <div className="combat-error">{suggestError}</div>}
        {battleError && <div className="combat-error">{battleError}</div>}

        {screenRead && (
          <div className="combat-cand-card" style={{ marginTop: 8 }}>
            <div className="combat-cand-header">
              <span className="combat-cand-title">
                Leitura da Tela: {screenRead.screen_type}
              </span>
              {screenRead.suggested_mode && (
                <span className="combat-pill">{screenRead.suggested_mode}</span>
              )}
            </div>
            <div className="combat-cand-meta" style={{ flexWrap: "wrap", gap: 8 }}>
              {screenRead.our_pc !== null && (
                <span><strong>Nosso PC:</strong> {screenRead.our_pc.toLocaleString("pt-BR")}</span>
              )}
              {screenRead.enemy_total_pc !== null && (
                <span><strong>PC Inimigo:</strong> {screenRead.enemy_total_pc.toLocaleString("pt-BR")}</span>
              )}
              {screenRead.detected_faction && (
                <span><strong>Facção:</strong> {screenRead.detected_faction}</span>
              )}
              {screenRead.special_rules_text && (
                <span><strong>Regra:</strong> {screenRead.special_rules_text}</span>
              )}
              {screenRead.screen_type === "stage_enemy_details" && (
                <span>
                  <strong>Stats:</strong> ATQ {screenRead.atk ?? "?"} · DEF {screenRead.def ?? "?"} · PV{" "}
                  {screenRead.hp ?? "?"} · Attr {formatAttr(screenRead.attribute)}
                </span>
              )}
              {screenRead.screen_type === "battle_active" && (
                <span>
                  <strong>Onda:</strong> {screenRead.wave_current}/{screenRead.wave_total} ·{" "}
                  <strong>Inimigos vivos:</strong> {screenRead.enemies_alive} · {screenRead.hand_summary}
                </span>
              )}
            </div>
            {screenRead.enemy_attributes.length > 0 && (
              <div className="combat-char-list" style={{ marginTop: 6 }}>
                {screenRead.enemy_attributes.map((attr, idx) => (
                  <span key={`${attr}-${idx}`} className={`combat-char-chip attr-${attr}`}>
                    <strong className="combat-attr-tag">{formatAttr(attr)}</strong> Slot {idx + 1}
                  </span>
                ))}
              </div>
            )}
            {screenRead.opponents.length > 0 && (
              <div className="combat-char-list" style={{ marginTop: 6 }}>
                {screenRead.opponents.map((opp) => (
                  <button
                    key={opp.slot}
                    className="btn btn-secondary"
                    style={{ padding: "3px 8px", fontSize: 12 }}
                    onClick={() => setEnemyPcOverride(opp.pc)}
                  >
                    Oponente #{opp.slot + 1}: {opp.pc.toLocaleString("pt-BR")} (Usar PC)
                  </button>
                ))}
              </div>
            )}
          </div>
        )}
      </section>

      {suggestResult && (
        <section className="combat-section">
          <div className="combat-result-header">
            <span>
              <strong>Resultado:</strong> {suggestResult.mode_id} ({suggestResult.objective})
            </span>
            <span className="combat-muted">
              Pool: {suggestResult.pool_size} · Avaliados: {suggestResult.candidates_evaluated} ·{" "}
              {suggestResult.elapsed_ms.toFixed(1)} ms
            </span>
          </div>
          {suggestResult.enemy_source === "generic_fallback" && (
            <div className="combat-muted" style={{ marginBottom: 6, fontSize: 12 }}>
              Dica: simulação usando inimigos genéricos. Clique em &ldquo;Ler Tela Atual (ADB)&rdquo; na Escalação/Detalhes/Arena para usar stats e atributos reais.
            </div>
          )}

          <div className="combat-cards-list">
            {suggestResult.multi_team_solution.length > 0
              ? suggestResult.multi_team_solution.map((c, idx) =>
                  renderCandidateCard(c, `Time ${idx + 1}`, `mt-${idx}`)
                )
              : suggestResult.recommendations.map((c, idx) =>
                  renderCandidateCard(c, `Opção #${idx + 1}`, `rec-${idx}`)
                )}
          </div>
        </section>
      )}

      <section className="combat-section">
        <div className="combat-memory-header">
          <button
            className="btn btn-ghost"
            onClick={() => setMemoryOpen((o) => !o)}
          >
            {memoryOpen ? "▾" : "▸"} Memória de Combate (SQLite)
          </button>

          {memoryOpen && (
            <div className="combat-buttons">
              <button
                className="btn btn-ghost"
                disabled={memoryLoading}
                onClick={() => handleLoadMemory(false)}
              >
                Atualizar Relatório
              </button>
              <button
                className="btn btn-ghost"
                disabled={memoryLoading}
                onClick={() => handleLoadMemory(true)}
              >
                Ingerir Sessões
              </button>
            </div>
          )}
        </div>

        {memoryOpen && (
          <div className="combat-memory-body">
            {memoryError && <div className="combat-error">{memoryError}</div>}
            {memoryData?.ingest_output && (
              <div className="combat-muted">{memoryData.ingest_output}</div>
            )}
            {!memoryLoading && (!memoryData?.db_exists || !memoryData.report || memoryData.report.total_sessions === 0) ? (
              <div className="combat-muted">
                Nenhuma sessão registrada ainda. Os dados aparecerão aqui após gravar batalhas em{" "}
                <code>data/combat_sessions/</code> e clicar em <strong>Ingerir Sessões</strong>.
              </div>
            ) : (
              memoryData?.report && (
                <>
                  <div className="combat-pills">
                    <span className="combat-pill">
                      Sessões: {memoryData.report.total_sessions} ({memoryData.report.wins}V /{" "}
                      {memoryData.report.losses}D)
                    </span>
                    {memoryData.report.actual_win_rate !== null && (
                      <span className="combat-pill">
                        Real: {(memoryData.report.actual_win_rate * 100).toFixed(1)}%
                      </span>
                    )}
                    {memoryData.report.avg_predicted_win_rate !== null && (
                      <span className="combat-pill">
                        Previsto: {(memoryData.report.avg_predicted_win_rate * 100).toFixed(1)}%
                      </span>
                    )}
                    {memoryData.report.brier_score !== null && (
                      <span className="combat-pill">
                        Brier: {memoryData.report.brier_score.toFixed(4)}
                      </span>
                    )}
                  </div>

                  {memoryData.report.expensive_errors.length > 0 && (
                    <div className="combat-expensive-box">
                      <strong>Erros Caros ({memoryData.report.expensive_errors.length}):</strong>
                      {memoryData.report.expensive_errors.slice(0, 5).map((ee) => (
                        <div key={ee.session_id} className="combat-expensive-item">
                          {ee.session_id} [{ee.mode_id}] pred={(ee.initial_win_rate * 100).toFixed(0)}% →{" "}
                          {ee.outcome} ({ee.reason})
                        </div>
                      ))}
                    </div>
                  )}

                  {memoryData.report.matchups.length > 0 && (
                    <table className="combat-table">
                      <thead>
                        <tr>
                          <th>Modo</th>
                          <th>Time Aliado</th>
                          <th>Jogos</th>
                          <th>Real</th>
                          <th>Previsto</th>
                        </tr>
                      </thead>
                      <tbody>
                        {memoryData.report.matchups.slice(0, 6).map((m, i) => (
                          <tr key={`${m.mode_id}-${i}`}>
                            <td>{m.mode_id}</td>
                            <td>{m.ally_team_key}</td>
                            <td>
                              {m.games} ({m.wins}V/{m.losses}D)
                            </td>
                            <td>
                              {m.actual_win_rate !== null
                                ? `${(m.actual_win_rate * 100).toFixed(0)}%`
                                : "—"}
                            </td>
                            <td>
                              {m.avg_predicted_win_rate !== null
                                ? `${(m.avg_predicted_win_rate * 100).toFixed(0)}%`
                                : "—"}
                            </td>
                          </tr>
                        ))}
                      </tbody>
                    </table>
                  )}
                </>
              )
            )}
          </div>
        )}
      </section>
    </div>
  );
}
