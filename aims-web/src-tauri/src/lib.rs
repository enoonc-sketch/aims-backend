//! AIMS 客户端（Tauri 2）：界面就是 aims-web，同一套 Vue 代码。
//! 桌面端额外提供：系统托盘（未确认报警数、快捷打开）、关闭窗口时缩到托盘、单实例、记住窗口位置、开机自启。

use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};

#[cfg(desktop)]
use tauri::{
    menu::{Menu, MenuItem, PredefinedMenuItem},
    tray::{MouseButton, MouseButtonState, TrayIconBuilder, TrayIconEvent},
    Emitter, Manager, WindowEvent,
};

static ALARMS: AtomicU32 = AtomicU32::new(0);
static CLOSE_TO_TRAY: AtomicBool = AtomicBool::new(true);

/// 前端轮询到未确认报警数后调用：更新托盘提示与菜单文字
#[tauri::command]
fn set_alarm_count(app: tauri::AppHandle, count: u32) {
    let old = ALARMS.swap(count, Ordering::Relaxed);
    #[cfg(desktop)]
    if old != count {
        if let Some(tray) = app.tray_by_id("main") {
            let tip = if count > 0 { format!("AIMS · {count} 条未确认报警") } else { "AIMS".to_string() };
            let _ = tray.set_tooltip(Some(tip));
            if let Ok(menu) = build_menu(&app, count) {
                let _ = tray.set_menu(Some(menu));
            }
        }
    }
    #[cfg(not(desktop))]
    let _ = (app, old);
}

/// 设置页开关：关闭窗口时缩到托盘（默认开）还是直接退出
#[tauri::command]
fn set_close_to_tray(enabled: bool) {
    CLOSE_TO_TRAY.store(enabled, Ordering::Relaxed);
}

#[cfg(desktop)]
fn build_menu(app: &tauri::AppHandle, alarms: u32) -> tauri::Result<Menu<tauri::Wry>> {
    let show = MenuItem::with_id(app, "show", "显示主窗口", true, None::<&str>)?;
    let alarm_label = if alarms > 0 { format!("报警（{alarms} 条未确认）") } else { "报警".to_string() };
    let alarm = MenuItem::with_id(app, "alarms", alarm_label, true, None::<&str>)?;
    let settings = MenuItem::with_id(app, "settings", "系统设置", true, None::<&str>)?;
    let sep = PredefinedMenuItem::separator(app)?;
    let quit = MenuItem::with_id(app, "quit", "退出 AIMS", true, None::<&str>)?;
    Menu::with_items(app, &[&show, &alarm, &settings, &sep, &quit])
}

#[cfg(desktop)]
fn show_main(app: &tauri::AppHandle, route: Option<&str>) {
    if let Some(w) = app.get_webview_window("main") {
        let _ = w.unminimize();
        let _ = w.show();
        let _ = w.set_focus();
    }
    if let Some(r) = route {
        let _ = app.emit("navigate", r);
    }
}

// ---------------- 自动更新（桌面） ----------------
// 端点只能在 Rust 侧运行时设置（JS 的 check() 不接受 endpoints），所以检查/安装都放在这里：
// 端点 = 用户连接的 AIMS 服务器，失败再回退到 tauri.conf.json 里配置的 GitHub 地址。
#[cfg(desktop)]
mod updates {
    use serde::Serialize;
    use std::sync::Mutex;
    use tauri::{Emitter, Manager};
    use tauri_plugin_updater::{Update, UpdaterExt};

    pub struct Pending(pub Mutex<Option<Update>>);

    #[derive(Serialize, Clone)]
    pub struct Info { version: String, notes: String, date: Option<String> }

    #[derive(Serialize, Clone)]
    pub struct Progress { downloaded: u64, total: Option<u64> }

    fn info(u: &Update) -> Info {
        Info { version: u.version.clone(), notes: u.body.clone().unwrap_or_default(), date: u.date.map(|d| d.to_string()) }
    }

    /// server_api：如 http://192.168.1.20:8000/api/v1；token：当前登录的 access token（更新接口需要登录）
    #[tauri::command]
    pub async fn check_update(app: tauri::AppHandle, server_api: String, token: String) -> Result<Option<Info>, String> {
        let endpoint = format!("{}/client/update/{{{{target}}}}/{{{{arch}}}}/{{{{current_version}}}}", server_api.trim_end_matches('/'));
        let url = endpoint.parse().map_err(|e| format!("bad server url: {e}"))?;
        let from_server = app
            .updater_builder()
            .endpoints(vec![url])
            .map_err(|e| e.to_string())?
            .header("Authorization", format!("Bearer {token}"))
            .map_err(|e| e.to_string())?
            .timeout(std::time::Duration::from_secs(30))
            .build()
            .map_err(|e| e.to_string())?
            .check()
            .await;
        let found = match from_server {
            Ok(u) => u,
            // 服务器不可用 / 没有该接口：回退到配置里的公网地址（现场不通外网时会再失败，前端显示错误即可）
            Err(_) => app.updater().map_err(|e| e.to_string())?.check().await.map_err(|e| e.to_string())?,
        };
        let out = found.as_ref().map(info);
        *app.state::<Pending>().0.lock().unwrap() = found;
        Ok(out)
    }

    /// 下载 + 安装（签名校验失败会报错，不会安装）；进度通过 update-progress 事件推给前端；装完重启
    #[tauri::command]
    pub async fn install_update(app: tauri::AppHandle) -> Result<(), String> {
        let update = app.state::<Pending>().0.lock().unwrap().take().ok_or("no pending update")?;
        let mut downloaded: u64 = 0;
        let h = app.clone();
        update
            .download_and_install(
                move |chunk, total| {
                    downloaded += chunk as u64;
                    let _ = h.emit("update-progress", Progress { downloaded, total });
                },
                || {},
            )
            .await
            .map_err(|e| e.to_string())?;
        app.restart();
    }
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    let mut builder = tauri::Builder::default();

    #[cfg(desktop)]
    {
        // 单实例：再次双击图标时把已有窗口叫到前台，而不是开第二个
        builder = builder
            .plugin(tauri_plugin_single_instance::init(|app, _argv, _cwd| show_main(app, None)))
            .plugin(tauri_plugin_window_state::Builder::default().build())
            .plugin(tauri_plugin_autostart::init(tauri_plugin_autostart::MacosLauncher::LaunchAgent, Some(vec!["--minimized"])))
            // 自动更新：端点在运行时由前端指定（= 用户连接的 AIMS 服务器），见 src/platform/updater.ts
            .plugin(tauri_plugin_updater::Builder::new().build())
            .plugin(tauri_plugin_process::init());
    }

    builder
        .plugin(tauri_plugin_http::init())
        .plugin(tauri_plugin_dialog::init())
        .plugin(tauri_plugin_fs::init())
        .plugin(tauri_plugin_notification::init())
        .plugin(tauri_plugin_opener::init())
        .invoke_handler({
            #[cfg(desktop)]
            {
                tauri::generate_handler![set_alarm_count, set_close_to_tray, updates::check_update, updates::install_update]
            }
            #[cfg(not(desktop))]
            {
                tauri::generate_handler![set_alarm_count, set_close_to_tray]
            }
        })
        .setup(|app| {
            #[cfg(desktop)]
            {
                app.manage(updates::Pending(std::sync::Mutex::new(None)));
                let handle = app.handle().clone();
                let menu = build_menu(&handle, 0)?;
                TrayIconBuilder::with_id("main")
                    .icon(app.default_window_icon().cloned().expect("bundle icon"))
                    .tooltip("AIMS")
                    .menu(&menu)
                    .show_menu_on_left_click(false)
                    .on_menu_event(|app, e| match e.id.as_ref() {
                        "show" => show_main(app, None),
                        "alarms" => show_main(app, Some("/alarms")),
                        "settings" => show_main(app, Some("/system")),
                        "quit" => app.exit(0),
                        _ => {}
                    })
                    .on_tray_icon_event(|tray, e| {
                        if let TrayIconEvent::Click { button: MouseButton::Left, button_state: MouseButtonState::Up, .. } = e {
                            show_main(tray.app_handle(), None);
                        }
                    })
                    .build(app)?;

                // 开机自启时带 --minimized：只进托盘不弹窗
                if std::env::args().any(|a| a == "--minimized") {
                    if let Some(w) = app.get_webview_window("main") {
                        let _ = w.hide();
                    }
                }
            }
            Ok(())
        })
        .on_window_event(|_window, _event| {
            #[cfg(desktop)]
            if let WindowEvent::CloseRequested { api, .. } = _event {
                if CLOSE_TO_TRAY.load(Ordering::Relaxed) {
                    api.prevent_close();
                    let _ = _window.hide();
                }
            }
        })
        .run(tauri::generate_context!())
        .expect("error while running AIMS client");
}
