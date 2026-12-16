#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod commands;
mod config;
mod process;

use process::BotProcessState;
use tauri::{Manager, WindowEvent};

fn main() {
    tauri::Builder::default()
        .manage(BotProcessState::default())
        .on_window_event(|window, event| {
            if let WindowEvent::CloseRequested { .. } = event {
                let state = window.state::<BotProcessState>();
                state.stop_sync_on_close();
            }
        })
        .invoke_handler(tauri::generate_handler![
            commands::start_routine,
            commands::stop_routine,
            commands::take_screenshot,
            commands::open_debug_folder,
            commands::open_latest_log,
            commands::check_adb_status,
            commands::fetch_monitor_status,
            commands::fetch_monitor_history,
            commands::load_run_audit,
            commands::read_debug_image,
            commands::list_recent_anomalies,
            commands::load_combat_modes,
            commands::run_suggest_team,
            commands::read_current_screen,
            commands::start_tactical_battle,
            commands::load_combat_memory_report,
        ])
        .run(tauri::generate_context!())
        .expect("erro ao iniciar tgbot_gui_next");
}
