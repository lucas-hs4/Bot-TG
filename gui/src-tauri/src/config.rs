use serde::Serialize;
use serde_json::Value;
use std::fs;
use std::path::{Path, PathBuf};

#[derive(Debug, Clone, Serialize)]
pub struct DeviceSettings {
    pub adb_path: String,
    pub device_id: String,
    pub telemetry_base_url: Option<String>,
}

pub fn resolve_project_root() -> Result<PathBuf, String> {
    if let Ok(cwd) = std::env::current_dir() {
        if let Some(found) = walk_up_for_device_json(&cwd) {
            return Ok(found);
        }
    }
    if let Ok(exe) = std::env::current_exe() {
        if let Some(parent) = exe.parent() {
            if let Some(found) = walk_up_for_device_json(parent) {
                return Ok(found);
            }
        }
    }
    Err("Nao foi possivel localizar a raiz do projeto (config/device.json).".to_string())
}

fn walk_up_for_device_json(start: &Path) -> Option<PathBuf> {
    let mut dir = Some(start);
    for _ in 0..8 {
        if let Some(d) = dir {
            if d.join("config").join("device.json").is_file() {
                return Some(d.to_path_buf());
            }
            dir = d.parent();
        } else {
            break;
        }
    }
    None
}

pub fn resolve_tgbot_exe(project_root: &Path) -> Result<PathBuf, String> {
    if let Ok(exe) = std::env::current_exe() {
        if let Some(dir) = exe.parent() {
            let sibling = dir.join("tgbot.exe");
            if sibling.is_file() {
                return Ok(sibling);
            }
        }
    }
    let release = project_root.join("build").join("Release").join("tgbot.exe");
    if release.is_file() {
        return Ok(release);
    }
    let debug = project_root.join("build").join("Debug").join("tgbot.exe");
    if debug.is_file() {
        return Ok(debug);
    }
    Err(format!(
        "tgbot.exe nao encontrado em {}. Compile o bot com build.bat.",
        release.display()
    ))
}

fn strip_jsonc_comments(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    let chars: Vec<char> = input.chars().collect();
    let mut i = 0;
    let mut in_string = false;
    let mut escape = false;

    while i < chars.len() {
        let c = chars[i];
        if in_string {
            out.push(c);
            if escape {
                escape = false;
            } else if c == '\\' {
                escape = true;
            } else if c == '"' {
                in_string = false;
            }
            i += 1;
            continue;
        }

        if c == '"' {
            in_string = true;
            out.push(c);
            i += 1;
            continue;
        }

        if c == '/' && i + 1 < chars.len() && chars[i + 1] == '/' {
            i += 2;
            while i < chars.len() && chars[i] != '\n' {
                i += 1;
            }
            continue;
        }

        if c == '/' && i + 1 < chars.len() && chars[i + 1] == '*' {
            i += 2;
            while i + 1 < chars.len() && !(chars[i] == '*' && chars[i + 1] == '/') {
                i += 1;
            }
            i += 2;
            continue;
        }

        out.push(c);
        i += 1;
    }
    out
}

fn derive_base_url(telemetry_url: &str) -> Option<String> {
    let trimmed = telemetry_url.trim();
    if trimmed.is_empty() {
        return None;
    }
    if let Some(scheme_idx) = trimmed.find("://") {
        let rest = &trimmed[scheme_idx + 3..];
        let host_end = rest.find('/').unwrap_or(rest.len());
        let base = &trimmed[..scheme_idx + 3 + host_end];
        Some(base.trim_end_matches('/').to_string())
    } else {
        None
    }
}

pub fn load_device_settings(project_root: &Path) -> Result<DeviceSettings, String> {
    let path = project_root.join("config").join("device.json");
    let raw = fs::read_to_string(&path)
        .map_err(|e| format!("Falha ao ler {}: {}", path.display(), e))?;
    let cleaned = strip_jsonc_comments(&raw);
    let json: Value = serde_json::from_str(&cleaned)
        .map_err(|e| format!("JSON invalido em config/device.json: {}", e))?;

    let adb_path = json
        .get("adb_path")
        .and_then(Value::as_str)
        .unwrap_or("adb")
        .to_string();
    let device_id = json
        .get("device_id")
        .and_then(Value::as_str)
        .unwrap_or("")
        .to_string();
    let telemetry_base_url = json
        .get("telemetry_url")
        .and_then(Value::as_str)
        .and_then(derive_base_url);

    Ok(DeviceSettings {
        adb_path,
        device_id,
        telemetry_base_url,
    })
}
