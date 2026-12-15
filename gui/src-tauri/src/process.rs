use serde::Serialize;
use std::io::{BufRead, BufReader};
use std::path::Path;
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};
use tauri::{AppHandle, Emitter};

#[cfg(windows)]
use std::os::windows::process::CommandExt;

#[cfg(windows)]
pub const CREATE_NO_WINDOW: u32 = 0x0800_0000;

#[derive(Clone, Serialize)]
pub struct BotExitPayload {
    pub exit_code: i32,
    pub manual_stop: bool,
}

struct ActiveProcess {
    child: Arc<Mutex<Child>>,
    pid: u32,
}

pub struct BotProcessState {
    active: Mutex<Option<ActiveProcess>>,
    running: Arc<AtomicBool>,
    stop_requested: Arc<AtomicBool>,
    stop_in_progress: Arc<AtomicBool>,
}

impl Default for BotProcessState {
    fn default() -> Self {
        Self {
            active: Mutex::new(None),
            running: Arc::new(AtomicBool::new(false)),
            stop_requested: Arc::new(AtomicBool::new(false)),
            stop_in_progress: Arc::new(AtomicBool::new(false)),
        }
    }
}

#[cfg(windows)]
fn signal_win32_stop_event(pid: u32) -> bool {
    use windows_sys::Win32::Foundation::CloseHandle;
    use windows_sys::Win32::System::Threading::{OpenEventW, SetEvent, EVENT_MODIFY_STATE};

    let name = format!("Local\\TgBotStop_{}\0", pid);
    let wide: Vec<u16> = name.encode_utf16().collect();
    unsafe {
        let handle = OpenEventW(EVENT_MODIFY_STATE, 0, wide.as_ptr());
        if !handle.is_null() {
            let ok = SetEvent(handle) != 0;
            CloseHandle(handle);
            return ok;
        }
    }
    false
}

#[cfg(not(windows))]
fn signal_win32_stop_event(_pid: u32) -> bool {
    false
}

impl BotProcessState {
    pub fn is_running(&self) -> bool {
        self.running.load(Ordering::SeqCst)
    }

    pub fn spawn_tgbot(
        &self,
        app: &AppHandle,
        exe_path: &Path,
        project_root: &Path,
        args: &[String],
    ) -> Result<(), String> {
        if self.running.swap(true, Ordering::SeqCst) {
            return Err("Ja existe um processo em execucao. Clique em Parar antes.".to_string());
        }

        self.stop_requested.store(false, Ordering::SeqCst);
        self.stop_in_progress.store(false, Ordering::SeqCst);

        let mut cmd = Command::new(exe_path);
        cmd.args(args)
            .current_dir(project_root)
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .stdin(Stdio::null());

        #[cfg(windows)]
        cmd.creation_flags(CREATE_NO_WINDOW);

        let mut child = match cmd.spawn() {
            Ok(c) => c,
            Err(e) => {
                self.running.store(false, Ordering::SeqCst);
                return Err(format!("Falha ao iniciar {}: {}", exe_path.display(), e));
            }
        };

        let pid = child.id();
        let stdout = child.stdout.take();
        let stderr = child.stderr.take();
        let child_arc = Arc::new(Mutex::new(child));

        {
            let mut guard = self.active.lock().map_err(|_| "Mutex poisoned".to_string())?;
            *guard = Some(ActiveProcess {
                child: Arc::clone(&child_arc),
                pid,
            });
        }

        if let Some(out) = stdout {
            let app_out = app.clone();
            thread::spawn(move || stream_pipe(out, app_out));
        }

        if let Some(err) = stderr {
            let app_err = app.clone();
            thread::spawn(move || stream_pipe(err, app_err));
        }

        let app_wait = app.clone();
        let running_flag = Arc::clone(&self.running);
        let stop_req_flag = Arc::clone(&self.stop_requested);
        let stop_prog_flag = Arc::clone(&self.stop_in_progress);
        let child_wait = Arc::clone(&child_arc);

        thread::spawn(move || {
            let exit_code = loop {
                {
                    if let Ok(mut guard) = child_wait.lock() {
                        match guard.try_wait() {
                            Ok(Some(status)) => break status.code().unwrap_or(1),
                            Ok(None) => {}
                            Err(_) => break 1,
                        }
                    } else {
                        break 1;
                    }
                }
                thread::sleep(Duration::from_millis(60));
            };

            let manual = stop_req_flag.load(Ordering::SeqCst);
            running_flag.store(false, Ordering::SeqCst);
            stop_prog_flag.store(false, Ordering::SeqCst);

            let _ = app_wait.emit(
                "bot-exit",
                BotExitPayload {
                    exit_code,
                    manual_stop: manual,
                },
            );
        });

        Ok(())
    }

    pub fn request_graceful_stop(&self, app: &AppHandle, timeout_ms: u64) -> Result<(), String> {
        if !self.is_running() {
            return Ok(());
        }
        if self.stop_in_progress.swap(true, Ordering::SeqCst) {
            return Ok(());
        }

        self.stop_requested.store(true, Ordering::SeqCst);

        let (child_arc, pid) = {
            let guard = self.active.lock().map_err(|_| "Mutex poisoned".to_string())?;
            match guard.as_ref() {
                Some(active) => (Arc::clone(&active.child), active.pid),
                None => {
                    self.stop_in_progress.store(false, Ordering::SeqCst);
                    return Ok(());
                }
            }
        };

        let app_clone = app.clone();
        let running_flag = Arc::clone(&self.running);
        let stop_prog_flag = Arc::clone(&self.stop_in_progress);

        thread::spawn(move || {
            for _ in 0..5 {
                if signal_win32_stop_event(pid) {
                    break;
                }
                if !running_flag.load(Ordering::SeqCst) {
                    stop_prog_flag.store(false, Ordering::SeqCst);
                    return;
                }
                thread::sleep(Duration::from_millis(100));
            }

            let deadline = Instant::now() + Duration::from_millis(timeout_ms);
            while running_flag.load(Ordering::SeqCst) && Instant::now() < deadline {
                thread::sleep(Duration::from_millis(80));
            }

            if running_flag.load(Ordering::SeqCst) {
                if let Ok(mut guard) = child_arc.lock() {
                    let _ = guard.kill();
                }
                let _ = app_clone.emit(
                    "bot-log",
                    "[GUI] Processo nao respondeu a parada limpa; encerramento forcado aplicado."
                        .to_string(),
                );
            }
            stop_prog_flag.store(false, Ordering::SeqCst);
        });

        Ok(())
    }

    pub fn stop_sync_on_close(&self) {
        if !self.is_running() {
            return;
        }
        self.stop_requested.store(true, Ordering::SeqCst);

        let maybe = {
            self.active
                .lock()
                .ok()
                .and_then(|g| g.as_ref().map(|a| (Arc::clone(&a.child), a.pid)))
        };

        if let Some((child_arc, pid)) = maybe {
            let _ = signal_win32_stop_event(pid);
            let deadline = Instant::now() + Duration::from_millis(1500);
            while self.running.load(Ordering::SeqCst) && Instant::now() < deadline {
                thread::sleep(Duration::from_millis(60));
            }
            if self.running.load(Ordering::SeqCst) {
                if let Ok(mut guard) = child_arc.lock() {
                    let _ = guard.kill();
                }
            }
        }
    }
}

fn stream_pipe<R: std::io::Read>(reader: R, app: AppHandle) {
    let mut buf_reader = BufReader::new(reader);
    let mut buf = Vec::with_capacity(512);
    loop {
        buf.clear();
        match buf_reader.read_until(b'\n', &mut buf) {
            Ok(0) => break,
            Ok(_) => {
                while matches!(buf.last(), Some(b'\n') | Some(b'\r')) {
                    buf.pop();
                }
                if !buf.is_empty() {
                    let line = String::from_utf8_lossy(&buf).into_owned();
                    let _ = app.emit("bot-log", line);
                }
            }
            Err(_) => break,
        }
    }
}
