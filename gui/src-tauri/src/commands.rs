use crate::config::{load_device_settings, resolve_project_root, resolve_tgbot_exe};
use crate::process::BotProcessState;
use base64::Engine;
use serde::Serialize;
use serde_json::Value;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::{Duration, SystemTime};
use tauri::{AppHandle, Emitter, State};

#[cfg(windows)]
use std::os::windows::process::CommandExt;

#[cfg(windows)]
use crate::process::CREATE_NO_WINDOW;

#[derive(Serialize)]
pub struct AdbStatus {
    pub connected: bool,
    pub device_id: String,
    pub message: String,
}

#[derive(Serialize)]
pub struct MonitorResponse {
    pub ok: bool,
    pub base_url: Option<String>,
    pub data: Option<Value>,
    pub error: Option<String>,
}

#[derive(Serialize)]
pub struct RunAuditPayload {
    pub exists: bool,
    pub audit: Option<Value>,
    pub has_lobby_entry: bool,
    pub has_lobby_exit: bool,
}

#[derive(Serialize)]
pub struct AnomalyItem {
    pub kind: String,
    pub name: String,
    pub rel_path: String,
    pub modified_epoch: u64,
    pub is_image: bool,
}

#[tauri::command]
pub fn start_routine(
    app: AppHandle,
    state: State<'_, BotProcessState>,
    routine: String,
    debug: bool,
) -> Result<(), String> {
    let root = resolve_project_root()?;
    let exe = resolve_tgbot_exe(&root)?;

    let trimmed = routine.trim();
    if trimmed.is_empty() {
        return Err("Rotina invalida.".to_string());
    }

    if trimmed == "full_run" && !root.join("config/routines/full_run.json").is_file() {
        return Err(
            "Arquivo config/routines/full_run.json nao encontrado. Rode: python tools/build_full_run.py"
                .to_string(),
        );
    }

    let mut args = vec!["--routine".to_string(), trimmed.to_string()];
    if debug {
        args.push("--debug".to_string());
    }

    let _ = app.emit(
        "bot-log",
        format!(
            "[GUI] Iniciando rotina: {}{}",
            trimmed,
            if debug { " (--debug)" } else { "" }
        ),
    );
    state.spawn_tgbot(&app, &exe, &root, &args)
}

#[tauri::command]
pub fn stop_routine(app: AppHandle, state: State<'_, BotProcessState>) -> Result<(), String> {
    if !state.is_running() {
        let _ = app.emit("bot-log", "[GUI] Nenhum processo em execucao.".to_string());
        return Ok(());
    }
    let _ = app.emit(
        "bot-log",
        "[GUI] Solicitando parada limpa do processo (aguardando fim seguro)...".to_string(),
    );
    state.request_graceful_stop(&app, 4000)
}

fn sanitize_screenshot_name(raw: &str) -> String {
    let mut cleaned: String = raw
        .trim()
        .chars()
        .filter(|c| c.is_alphanumeric() || matches!(c, '_' | '-' | '.' | ' '))
        .collect();
    cleaned = cleaned.trim().to_string();
    if cleaned.is_empty() {
        return String::new();
    }
    if !cleaned.to_lowercase().ends_with(".png") {
        cleaned.push_str(".png");
    }
    cleaned
}

fn next_incremental_screenshot(root: &Path) -> Result<String, String> {
    let debug_dir = root.join("debug");
    fs::create_dir_all(&debug_dir)
        .map_err(|e| format!("Falha ao criar pasta debug/: {}", e))?;

    let mut candidate = debug_dir.join("tela.png");
    let mut rel = "debug/tela.png".to_string();
    let mut idx = 1usize;
    while candidate.exists() {
        rel = format!("debug/tela({}).png", idx);
        candidate = root.join(&rel);
        idx += 1;
    }
    Ok(rel)
}

#[tauri::command]
pub fn take_screenshot(
    app: AppHandle,
    state: State<'_, BotProcessState>,
    custom_name: Option<String>,
) -> Result<String, String> {
    if state.is_running() {
        return Err("Aguarde ou pare a execucao atual antes de tirar screenshot.".to_string());
    }

    let root = resolve_project_root()?;
    let exe = resolve_tgbot_exe(&root)?;
    fs::create_dir_all(root.join("debug"))
        .map_err(|e| format!("Falha ao criar pasta debug/: {}", e))?;

    let rel_path = match custom_name {
        Some(name) if !name.trim().is_empty() => {
            let safe = sanitize_screenshot_name(&name);
            if safe.is_empty() {
                return Err("Nome de screenshot invalido.".to_string());
            }
            format!("debug/{}", safe)
        }
        _ => next_incremental_screenshot(&root)?,
    };

    let args = vec!["--screenshot".to_string(), rel_path.clone()];
    let _ = app.emit("bot-log", format!("[GUI] Iniciando: Screenshot ({})", rel_path));
    state.spawn_tgbot(&app, &exe, &root, &args)?;
    Ok(rel_path)
}

#[tauri::command]
pub fn open_debug_folder() -> Result<(), String> {
    let root = resolve_project_root()?;
    let debug_dir = root.join("debug");
    fs::create_dir_all(&debug_dir)
        .map_err(|e| format!("Falha ao criar pasta debug/: {}", e))?;

    let mut cmd = Command::new("explorer");
    cmd.arg(&debug_dir);
    #[cfg(windows)]
    cmd.creation_flags(CREATE_NO_WINDOW);
    cmd.spawn()
        .map_err(|e| format!("Falha ao abrir Explorer: {}", e))?;
    Ok(())
}

#[tauri::command]
pub fn open_latest_log() -> Result<(), String> {
    let root = resolve_project_root()?;
    let log_path = root.join("logs").join("latest.log");
    if !log_path.is_file() {
        return Err("Arquivo logs/latest.log ainda nao existe.".to_string());
    }

    let mut cmd = Command::new("cmd");
    cmd.args(["/C", "start", "", &log_path.to_string_lossy()]);
    #[cfg(windows)]
    cmd.creation_flags(CREATE_NO_WINDOW);
    cmd.spawn()
        .map_err(|e| format!("Falha ao abrir latest.log: {}", e))?;
    Ok(())
}

#[tauri::command]
pub async fn check_adb_status() -> AdbStatus {
    let root = match resolve_project_root() {
        Ok(r) => r,
        Err(e) => {
            return AdbStatus {
                connected: false,
                device_id: String::new(),
                message: e,
            };
        }
    };

    let cfg = match load_device_settings(&root) {
        Ok(c) => c,
        Err(e) => {
            return AdbStatus {
                connected: false,
                device_id: String::new(),
                message: e,
            };
        }
    };

    let adb_path = cfg.adb_path.clone();
    let device_id = cfg.device_id.clone();

    let output = tauri::async_runtime::spawn_blocking(move || {
        let mut cmd = Command::new(&adb_path);
        cmd.arg("devices");
        #[cfg(windows)]
        cmd.creation_flags(CREATE_NO_WINDOW);
        cmd.output()
    })
    .await;

    match output {
        Ok(Ok(out)) => {
            let stdout = String::from_utf8_lossy(&out.stdout);
            let mut found_any = false;
            let mut found_target = false;
            for line in stdout.lines().skip(1) {
                let parts: Vec<&str> = line.split_whitespace().collect();
                if parts.len() >= 2 && parts[1] == "device" {
                    found_any = true;
                    if !device_id.is_empty() && parts[0] == device_id {
                        found_target = true;
                    }
                }
            }
            let connected = if device_id.is_empty() {
                found_any
            } else {
                found_target || found_any
            };
            AdbStatus {
                connected,
                device_id: device_id.clone(),
                message: if connected {
                    format!("ADB conectado ({})", device_id)
                } else {
                    "Emulador offline".to_string()
                },
            }
        }
        _ => AdbStatus {
            connected: false,
            device_id,
            message: "Falha ao executar adb devices".to_string(),
        },
    }
}

async fn fetch_monitor_endpoint(endpoint: &str) -> MonitorResponse {
    let root = match resolve_project_root() {
        Ok(r) => r,
        Err(e) => {
            return MonitorResponse {
                ok: false,
                base_url: None,
                data: None,
                error: Some(e),
            };
        }
    };

    let cfg = match load_device_settings(&root) {
        Ok(c) => c,
        Err(e) => {
            return MonitorResponse {
                ok: false,
                base_url: None,
                data: None,
                error: Some(e),
            };
        }
    };

    let base_url = match cfg.telemetry_base_url {
        Some(url) => url,
        None => {
            return MonitorResponse {
                ok: false,
                base_url: None,
                data: None,
                error: Some("telemetry_url nao configurado em config/device.json.".to_string()),
            };
        }
    };

    let client = match reqwest::Client::builder()
        .timeout(Duration::from_millis(2500))
        .build()
    {
        Ok(c) => c,
        Err(e) => {
            return MonitorResponse {
                ok: false,
                base_url: Some(base_url),
                data: None,
                error: Some(format!("Erro cliente HTTP: {}", e)),
            };
        }
    };

    let full_url = format!("{}{}", base_url, endpoint);
    match client.get(&full_url).send().await {
        Ok(resp) if resp.status().is_success() => match resp.json::<Value>().await {
            Ok(json) => MonitorResponse {
                ok: true,
                base_url: Some(base_url),
                data: Some(json),
                error: None,
            },
            Err(e) => MonitorResponse {
                ok: false,
                base_url: Some(base_url),
                data: None,
                error: Some(format!("JSON invalido do monitor: {}", e)),
            },
        },
        Ok(resp) => MonitorResponse {
            ok: false,
            base_url: Some(base_url),
            data: None,
            error: Some(format!("Servidor retornou HTTP {}", resp.status().as_u16())),
        },
        Err(_) => MonitorResponse {
            ok: false,
            base_url: Some(base_url),
            data: None,
            error: Some("Servidor de monitoramento inacessivel (verifique Tailscale/rede).".to_string()),
        },
    }
}

#[tauri::command]
pub async fn fetch_monitor_status() -> MonitorResponse {
    fetch_monitor_endpoint("/api/status").await
}

#[tauri::command]
pub async fn fetch_monitor_history() -> MonitorResponse {
    fetch_monitor_endpoint("/api/history?limit=150").await
}

#[tauri::command]
pub fn load_run_audit() -> Result<RunAuditPayload, String> {
    let root = resolve_project_root()?;
    let last_run = root.join("debug").join("last_run");
    let audit_path = last_run.join("run_audit.json");
    let has_lobby_entry = last_run.join("lobby_entry.png").is_file();
    let has_lobby_exit = last_run.join("lobby_exit.png").is_file();

    if !audit_path.is_file() {
        return Ok(RunAuditPayload {
            exists: false,
            audit: None,
            has_lobby_entry,
            has_lobby_exit,
        });
    }

    let raw = fs::read_to_string(&audit_path)
        .map_err(|e| format!("Falha ao ler run_audit.json: {}", e))?;
    let json: Value = serde_json::from_str(&raw)
        .map_err(|e| format!("JSON invalido em run_audit.json: {}", e))?;

    Ok(RunAuditPayload {
        exists: true,
        audit: Some(json),
        has_lobby_entry,
        has_lobby_exit,
    })
}

#[tauri::command]
pub fn read_debug_image(rel_path: String) -> Result<String, String> {
    let root = resolve_project_root()?;
    let debug_root = fs::canonicalize(root.join("debug"))
        .map_err(|_| "Pasta debug/ ainda nao existe.".to_string())?;

    let normalized = rel_path.replace('\\', "/");
    let trimmed = normalized
        .strip_prefix("debug/")
        .unwrap_or(&normalized);

    let candidate: PathBuf = debug_root.join(trimmed);
    let canonical = fs::canonicalize(&candidate)
        .map_err(|_| format!("Imagem nao encontrada: {}", rel_path))?;

    if !canonical.starts_with(&debug_root) {
        return Err("Acesso negado fora da pasta debug/.".to_string());
    }

    let bytes = fs::read(&canonical)
        .map_err(|e| format!("Falha ao ler imagem: {}", e))?;
    let encoded = base64::engine::general_purpose::STANDARD.encode(bytes);
    Ok(format!("data:image/png;base64,{}", encoded))
}

#[tauri::command]
pub fn list_recent_anomalies() -> Result<Vec<AnomalyItem>, String> {
    let root = resolve_project_root()?;
    let mut items: Vec<AnomalyItem> = Vec::new();

    let anomalies_dir = root.join("debug").join("anomalies");
    if let Ok(entries) = fs::read_dir(&anomalies_dir) {
        for entry in entries.flatten() {
            let path = entry.path();
            if path.is_file()
                && path
                    .extension()
                    .and_then(|e| e.to_str())
                    .map(|e| e.eq_ignore_ascii_case("png"))
                    .unwrap_or(false)
            {
                let name = entry.file_name().to_string_lossy().into_owned();
                let modified_epoch = entry
                    .metadata()
                    .and_then(|m| m.modified())
                    .ok()
                    .and_then(|t| t.duration_since(SystemTime::UNIX_EPOCH).ok())
                    .map(|d| d.as_secs())
                    .unwrap_or(0);
                items.push(AnomalyItem {
                    kind: "anomaly".to_string(),
                    rel_path: format!("debug/anomalies/{}", name),
                    name,
                    modified_epoch,
                    is_image: true,
                });
            }
        }
    }

    let crash_dir = root.join("debug").join("crash_dump");
    if let Ok(entries) = fs::read_dir(&crash_dir) {
        for entry in entries.flatten() {
            let path = entry.path();
            if path.is_dir() {
                let name = entry.file_name().to_string_lossy().into_owned();
                let modified_epoch = entry
                    .metadata()
                    .and_then(|m| m.modified())
                    .ok()
                    .and_then(|t| t.duration_since(SystemTime::UNIX_EPOCH).ok())
                    .map(|d| d.as_secs())
                    .unwrap_or(0);
                items.push(AnomalyItem {
                    kind: "crash_dump".to_string(),
                    rel_path: format!("debug/crash_dump/{}", name),
                    name,
                    modified_epoch,
                    is_image: false,
                });
            }
        }
    }

    items.sort_by(|a, b| b.modified_epoch.cmp(&a.modified_epoch));
    items.truncate(15);
    Ok(items)
}
