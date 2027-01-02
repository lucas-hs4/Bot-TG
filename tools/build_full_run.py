#!/usr/bin/env python3
"""Gera config/routines/full_run.json a partir de dailies.json e dailies_combat.json."""

from __future__ import annotations

import copy
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DAILIES_PATH = ROOT / "config" / "routines" / "dailies.json"
COMBAT_PATH = ROOT / "config" / "routines" / "dailies_combat.json"
OUT_PATH = ROOT / "config" / "routines" / "full_run.json"


GLOBAL_ORDER = [
    "LOADING_OVERLAY",
    "LOADING_SCENE_SCREEN",
    "AUTO_REPEAT_NEXT_BATTLE",
    "AUTO_REPEAT_VICTORY_OVERLAY",
    "POPUP_CELULA_RECOMENDADA",
    "POPUP_REWARD",
    "POPUP_TITULO_OBTIDO",
    "POPUP_COMBATE_TEMPO_REAL",
    "POPUP_IR_PARA_EVENTO",
    "POPUP_EVENTO_CERCO",
    "URGENTE_EMERGENCIA_CONCLUIDA",
    "LOGIN_BEGINNER",
    "LOGIN_7DAYS",
    "LOGIN_MONTHLY",
    "LOGIN_MONTHLY_PREMIUM",
    "RECRUIT_SKIP",
    "AFK_REWARD_MODAL",
    "POPUP_LIMITED_OFFER",
    "COMISSAO_VARREDURA_CONFIRM",
    "COMISSAO_ATUALIZAR_CANCEL",
    "DECOMPOR_CONFIRM_MODAL",
    "POPUP_RECRUIT_DIAMANTES",
    "POPUP_RECRUIT_BILHETE",
    "POPUP_REEMBOLSO_10X",
    "POPUP_DICA",
    "FONTE_CONFIRM_MODAL",
    "GOLD_SELL_MODAL",
    "ENERGY_REFILL_MODAL",
    "POPUP_NOVOS_LEILOES",
    "POPUP_CONVITE_SUSPENDER",
    "POPUP_PACOTE_CORRENTE",
    "POPUP_ASSISTENCIA_EQUIPE",
    "MODAL_RED_X_EXIT",
]


def index_by_id(items: list[dict]) -> dict[str, dict]:
    return {item["id"]: copy.deepcopy(item) for item in items}


def dedup_preserve(seq: list[str]) -> list[str]:
    seen: set[str] = set()
    out: list[str] = []
    for x in seq:
        if x not in seen:
            seen.add(x)
            out.append(x)
    return out


def merge_global_handlers(dailies: dict, combat: dict) -> list[dict]:
    d_map = index_by_id(dailies["global_handlers"])
    c_map = index_by_id(combat["global_handlers"])
    merged_map = {**d_map, **c_map}

    # Cuidado 1: POPUP_REWARD usa action[0] contextual do combat + action[1] padrao do dailies (com wait_stable)
    pr_combat = c_map["POPUP_REWARD"]
    pr_dailies = d_map["POPUP_REWARD"]
    pr = copy.deepcopy(pr_dailies)
    pr["actions"] = [
        copy.deepcopy(pr_combat["actions"][0]),
        copy.deepcopy(pr_dailies["actions"][0]),
    ]
    merged_map["POPUP_REWARD"] = pr

    result: list[dict] = []
    used: set[str] = set()
    for gid in GLOBAL_ORDER:
        if gid in merged_map:
            result.append(merged_map[gid])
            used.add(gid)
    # Qualquer handler futuro nao listado explicitamente entra antes de MODAL_RED_X_EXIT
    extras = [v for k, v in merged_map.items() if k not in used]
    if extras:
        if result and result[-1]["id"] == "MODAL_RED_X_EXIT":
            result = result[:-1] + extras + [result[-1]]
        else:
            result.extend(extras)
    return result


def build_exploracao_state(d_states: dict[str, dict], c_states: dict[str, dict]) -> dict:
    exp = copy.deepcopy(d_states["EXPLORACAO_SCREEN"])
    etl = copy.deepcopy(c_states["EVENTO_TEMPO_LIMITADO_HUB"])

    # action[0] (varredura) e action[1] (desconstrucao) de EXPLORACAO_SCREEN
    act_varredura = copy.deepcopy(exp["actions"][0])
    act_desconstrucao = copy.deepcopy(exp["actions"][1])
    # action[0] de EVENTO_TEMPO_LIMITADO_HUB (card Evento de Instancia)
    act_instancia = copy.deepcopy(etl["actions"][0])
    act_instancia["unless_flag"] = "evento_instancia_done"
    act_instancia["roi"] = [1110, 235, 95, 85]
    act_instancia["point"] = [840, 380]
    act_instancia["wait_ms"] = [1400, 2000]
    act_instancia["wait_stable"] = True
    # Entrada para Desafio de Pontos (se presente no hub rotativo)
    act_desafio_pontos = copy.deepcopy(
        next(a for a in etl["actions"] if a.get("if_template") == "combat/hub_card_desafio_pontos.png")
    )
    # Fallback btn_home com set_flag evento_instancia_done
    act_home = copy.deepcopy(etl["actions"][-1])
    act_home["set_flag"] = "evento_instancia_done"

    exp["actions"] = [act_varredura, act_desconstrucao, act_instancia, act_desafio_pontos, act_home]
    exp["expected_next"] = [
        "EXPLORACAO_VARREDURA_MODAL",
        "DESCONSTRUCAO_SCREEN",
        "MISSOES_FASE_SCREEN",
        "EVENTO_INSTANCIA_HUB",
        "DESAFIO_PONTOS_SCREEN",
        "LOBBY",
    ]
    return exp


def build_lobby_state(d_states: dict[str, dict], c_states: dict[str, dict]) -> dict:
    ld = copy.deepcopy(d_states["LOBBY"])
    lc = copy.deepcopy(c_states["LOBBY"])
    da = ld["actions"]
    ca = lc["actions"]

    def find_d(pred):
        for a in da:
            if pred(a):
                return copy.deepcopy(a)
        raise RuntimeError("Acao esperada nao encontrada em dailies.LOBBY")

    def find_c(pred):
        for a in ca:
            if pred(a):
                return copy.deepcopy(a)
        raise RuntimeError("Acao esperada nao encontrada em dailies_combat.LOBBY")

    act_boot_wait = find_d(lambda a: a.get("action") == "wait" and a.get("once") is True and a.get("wait_stable") is True and "set_flag" not in a)
    act_mail = find_d(lambda a: a.get("if_template") == "lobby/btn_mail_alert.png" and "if_flag" not in a)
    act_friends = find_d(lambda a: a.get("if_template") == "lobby/btn_friends.png")
    act_assistant = find_d(lambda a: a.get("if_template") == "lobby/btn_assistant_alert.png")
    act_combate = find_c(lambda a: a.get("if_template") == "lobby/btn_combate.png")
    act_loja = find_d(lambda a: a.get("roi") == [68, 530, 50, 46] and "if_flag" not in a)
    act_evento = find_d(lambda a: a.get("roi") == [166, 530, 50, 46] and "if_flag" not in a)
    act_tempo_lim = find_d(lambda a: a.get("roi") == [262, 530, 50, 46] and "if_flag" not in a)
    act_celebracao = find_d(lambda a: a.get("roi") == [356, 530, 54, 48] and "if_flag" not in a)
    act_carrossel_arrow = find_d(lambda a: a.get("roi") == [470, 350, 50, 50] and "if_flag" not in a)
    act_retorno = find_d(lambda a: a.get("roi") == [360, 345, 55, 55] and "if_flag" not in a)
    act_carrossel_1 = find_d(lambda a: a.get("roi") == [165, 338, 55, 55] and "if_flag" not in a)
    act_carrossel_2 = find_d(lambda a: a.get("roi") == [305, 336, 55, 50] and "if_flag" not in a)
    act_world_boss = find_c(lambda a: a.get("if_template") == "combat/lobby_chefe_mundial_label.png")
    act_carnaval = find_d(lambda a: a.get("roi") == [1035, 100, 55, 55])

    act_iguaria_1 = find_d(lambda a: a.get("if_template") == "lobby/banner_desafiavel.png")
    act_iguaria_1["verify_effect"] = True
    act_iguaria_1["verify_roi"] = [280, 95, 130, 55]
    act_iguaria_1["verify_min_diff"] = 4.0
    act_iguaria_1["verify_delay_ms"] = 600

    act_iguaria_2 = find_d(lambda a: a.get("if_template") == "lobby/banner_disponivel.png")
    act_iguaria_2["verify_effect"] = True
    act_iguaria_2["verify_roi"] = [280, 95, 130, 55]
    act_iguaria_2["verify_min_diff"] = 4.0
    act_iguaria_2["verify_delay_ms"] = 600

    act_ranking_core = find_d(lambda a: a.get("roi") == [430, 615, 45, 45] and "if_flag" not in a)
    act_ranking_pico = find_d(lambda a: a.get("if_template") == "lobby/pico_ranking_alert.png" and "if_flag" not in a)
    act_recrutar = find_d(lambda a: a.get("if_template") == "lobby/recrutar_alert_badge.png")
    act_batalha_corrente = find_d(lambda a: a.get("roi") == [1215, 455, 58, 70] and "if_flag" not in a)
    act_investigacao = find_d(lambda a: a.get("if_template") == "lobby/btn_investigacao.png")
    act_organizacao = find_d(lambda a: a.get("if_template") == "guild/btn_organizacao.png")
    act_anteiku_bar = find_d(lambda a: a.get("roi") == [522, 620, 46, 42])
    act_conquistas = find_d(lambda a: a.get("roi") == [615, 615, 60, 48] and "if_flag" not in a)
    act_comissao_recheck = find_c(lambda a: a.get("if_template") == "combat/lobby_combate_concluido.png")

    pass2_actions = [
        copy.deepcopy(a)
        for a in da
        if a.get("set_flag") == "lobby_pass2" or a.get("if_flag") == "lobby_pass2"
    ]
    act_missions = find_d(lambda a: a.get("if_template") == "lobby/btn_missions_left.png" and "if_flag" not in a)
    act_final_wait = {"action": "wait", "once": True, "wait_ms": [400, 600]}
    act_finish = {"action": "finish"}

    ld["actions"] = [
        act_boot_wait,
        act_mail,
        act_friends,
        act_assistant,
        act_combate,
        act_loja,
        act_evento,
        act_tempo_lim,
        act_celebracao,
        act_carrossel_arrow,
        act_retorno,
        act_carrossel_1,
        act_carrossel_2,
        act_world_boss,
        act_carnaval,
        act_iguaria_1,
        act_iguaria_2,
        act_ranking_core,
        act_ranking_pico,
        act_recrutar,
        act_batalha_corrente,
        act_investigacao,
        act_organizacao,
        act_anteiku_bar,
        act_conquistas,
        act_comissao_recheck,
        *pass2_actions,
        act_missions,
        act_final_wait,
        act_finish,
    ]

    # Uniao completa de expected_next preservando tanto EXPLORACAO_SCREEN quanto EVENTO_TEMPO_LIMITADO_HUB
    combined_next = ld.get("expected_next", []) + lc.get("expected_next", [])
    ld["expected_next"] = dedup_preserve(combined_next)
    return ld


def merge_states(dailies: dict, combat: dict) -> list[dict]:
    d_states = index_by_id(dailies["states"])
    c_states = index_by_id(combat["states"])

    # Cuidado 3: preservar ordem relativa de combat (modais acima das telas-pai) e dailies, LOBBY por ultimo
    ordered: list[dict] = []
    seen: set[str] = set()

    def add_state(st: dict) -> None:
        sid = st["id"]
        if sid in seen:
            return
        seen.add(sid)
        if "expected_next" in st:
            st["expected_next"] = dedup_preserve(st["expected_next"])
        ordered.append(st)

    # Boot/Title primeiro
    for sid in ("LDPLAYER_HOME", "BOOT_LOADING_SCREEN", "TITLE_SCREEN"):
        if sid in d_states:
            add_state(copy.deepcopy(d_states[sid]))

    # Estados de combate na ordem original (modais acima das telas-pai), pulando EVENTO_TEMPO_LIMITADO_HUB e LOBBY
    for st in combat["states"]:
        sid = st["id"]
        if sid in ("LDPLAYER_HOME", "BOOT_LOADING_SCREEN", "TITLE_SCREEN", "EVENTO_TEMPO_LIMITADO_HUB", "LOBBY"):
            continue
        add_state(copy.deepcopy(st))

    # Estados de dailies na ordem original, substituindo EXPLORACAO_SCREEN pela versao fundida e pulando LOBBY
    for st in dailies["states"]:
        sid = st["id"]
        if sid == "LOBBY":
            continue
        if sid == "EXPLORACAO_SCREEN":
            add_state(build_exploracao_state(d_states, c_states))
            if "EVENTO_TEMPO_LIMITADO_HUB" in c_states:
                add_state(copy.deepcopy(c_states["EVENTO_TEMPO_LIMITADO_HUB"]))
        else:
            add_state(copy.deepcopy(st))

    # LOBBY sempre por ultimo
    add_state(build_lobby_state(d_states, c_states))
    return ordered


def validate_routine(routine: dict) -> list[str]:
    errors: list[str] = []

    g_ids = [g["id"] for g in routine["global_handlers"]]
    if len(g_ids) != len(set(g_ids)):
        errors.append("IDs duplicados em global_handlers")

    s_ids = [s["id"] for s in routine["states"]]
    if len(s_ids) != len(set(s_ids)):
        errors.append("IDs duplicados em states")

    if not s_ids or s_ids[-1] != "LOBBY":
        errors.append("LOBBY nao e o ultimo estado em states")

    state_set = set(s_ids)
    all_set = state_set | set(g_ids)

    if "EVENTO_TEMPO_LIMITADO_HUB" not in state_set:
        errors.append("EVENTO_TEMPO_LIMITADO_HUB ausente em full_run")

    for s in routine["states"]:
        for nxt in s.get("expected_next", []):
            if nxt not in state_set:
                errors.append(f"{s['id']}.expected_next referencia estado inexistente: {nxt}")
        for idx, act in enumerate(s.get("actions", [])):
            for rst in act.get("reset_action_counts_for_states", []):
                if rst not in all_set:
                    errors.append(f"{s['id']}[{idx}].reset_action_counts_for_states invalido: {rst}")

    # Verificar ordem critica de modais acima das telas-pai
    pos = {sid: i for i, sid in enumerate(s_ids)}
    modal_pairs = [
        ("CERCO_BUFF_MODAL", "CERCO_SCREEN"),
        ("CERCO_STAGE_MODAL", "CERCO_SCREEN"),
        ("EVENTO_INSTANCIA_CONFIG", "EVENTO_INSTANCIA_HUB"),
        ("EVENTO_INSTANCIA_RESULTADO", "EVENTO_INSTANCIA_HUB"),
        ("WORLD_BOSS_VICTORY", "WORLD_BOSS_SCREEN"),
        ("WORLD_BOSS_REWARD_BANNER", "WORLD_BOSS_SCREEN"),
        ("BATTLE_RESULT_SCREEN", "BATTLE_ACTIVE"),
        ("COMISSAO_CONCLUIDA_SCREEN", "COMISSAO_HUB"),
        ("COMISSAO_PREVIEW_MODAL", "COMISSAO_HUB"),
        ("TAREFA_URGENTE_SCREEN", "COMISSAO_HUB"),
    ]
    for modal, parent in modal_pairs:
        if pos.get(modal, 9999) >= pos.get(parent, -1):
            errors.append(f"Ordem invalida: {modal} deve vir antes de {parent}")

    return errors


def main() -> int:
    dailies = json.loads(DAILIES_PATH.read_text(encoding="utf-8"))
    combat = json.loads(COMBAT_PATH.read_text(encoding="utf-8"))

    # Raiz preservando todas as chaves de configuracao (incl. financial_guard_*)
    full_run: dict = {}
    for k, v in dailies.items():
        if k in ("global_handlers", "states"):
            continue
        full_run[k] = copy.deepcopy(v)

    full_run["routine_name"] = "full_run"
    full_run["reset_hour"] = 10
    full_run["anomaly_nav_dim_roi"] = [25, 55, 40, 35]
    full_run["anomaly_nav_dim_max_luma"] = 38.0
    full_run["anomaly_unknown_timeout_sec"] = 15

    full_run["global_handlers"] = merge_global_handlers(dailies, combat)
    full_run["states"] = merge_states(dailies, combat)

    errors = validate_routine(full_run)
    if errors:
        print("ERROS DE VALIDACAO:", file=sys.stderr)
        for e in errors:
            print(f"  - {e}", file=sys.stderr)
        return 1

    OUT_PATH.write_text(
        json.dumps(full_run, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )
    print(
        f"OK: {OUT_PATH.relative_to(ROOT)} gerado | "
        f"global_handlers={len(full_run['global_handlers'])} | "
        f"states={len(full_run['states'])} | errors=0"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
