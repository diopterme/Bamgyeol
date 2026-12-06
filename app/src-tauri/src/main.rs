//! 앱 화면의 뒤쪽: 원본 열기(보는 장 근처만 훑기)·밝기 먼저 훑기·미리보기(엔진 직접), 작업 줄(vn-render 따로 띄움).
//! 두 방식: 앱(Tauri 창) / `--server`(창 없이 뒤에서, 다른 기기 브라우저로 — server.rs). 명령은 둘 다 `call` 하나로.
#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")] // 윈도우: 까만 창 없이 앱만
mod avif;
mod cmds;
mod jobs;
mod server;
mod session;
mod util;
mod ws;

use std::path::{Path, PathBuf};
use std::sync::atomic::AtomicU64;
use std::sync::{Arc, Mutex, OnceLock};

use serde::de::DeserializeOwned;
use serde_json::{json, Value};
use tauri::ipc::Response;
use tauri::{Emitter, Manager, State};
use tauri_plugin_dialog::DialogExt;
use vn::engine;

use cmds::{auto, noise, open, queue, sky, with_session};
use jobs::Jobs;
use session::Session;

/// 화면에 소식 보내기(앱 = Tauri 이벤트, 서버 = server::Hub)
type Emit = Box<dyn Fn(&str, Value) + Send + Sync>;
/// 열기 화면 큰 그림 (gen, 높이, 폭, RGB)
type Pic = (u64, usize, usize, Vec<u8>);
/// 훑기 전 장면 줄 그림 (gen, 높이, 폭, 장 번호, RGB)
type Strip = (u64, usize, usize, Vec<usize>, Vec<u8>);

pub struct App {
    gen: AtomicU64,      // 원본을 열 때마다 1 늘림 → 앞서 하던 훑기는 그만둠
    full_gen: AtomicU64, // 밝기 먼저 훑기를 하는 원본(gen, 0 = 안 함) — 두 번 누름 막기
    scan_run: AtomicU64, // 깜빡임 재기 그만두기(scan_stop)마다 1 늘림 → 하던 전체 훑기만 멈춤
    session: Mutex<Option<Session>>,
    pic: Mutex<Option<Pic>>,
    strip: Mutex<Option<Strip>>,
    lumas: Mutex<Option<(String, String)>>, // 밝기 먼저 훑기 해 둔 (원본 경로, 밝기 파일) — 작업 줄 렌더가 다시 씀
    jobs: Arc<Jobs>,
    ws: OnceLock<(u16, String)>, // 미리보기 WebSocket (포트, 열쇠) — 앱 윈도우만
    data: PathBuf,               // 앱 자료 폴더(앱·서버 같은 곳)
    emit: Emit,
}

pub type Ctx = Arc<App>;

impl App {
    fn new(data: PathBuf, emit: Emit) -> Ctx {
        let st = Arc::new(App {
            gen: AtomicU64::new(0),
            full_gen: AtomicU64::new(0),
            scan_run: AtomicU64::new(0),
            session: Mutex::new(None),
            pic: Mutex::new(None),
            strip: Mutex::new(None),
            lumas: Mutex::new(None),
            jobs: Jobs::load(&data),
            ws: OnceLock::new(),
            data,
            emit,
        });
        let c = st.clone();
        st.jobs.clone().run(move |list| c.send("jobs", json!(list)));
        st
    }

    fn send(&self, ev: &str, v: Value) {
        (self.emit)(ev, v)
    }
}

type Res<T> = Result<T, String>;

/// 설치 파일에 넣은 도구(ffmpeg·JXL·exiftool, 윈도우 HEIC = libheif)를 맨 앞에. 개발 중엔 없음 → 화면에서 연 앱(파인더·탐색기)은
/// PATH 가 짧아 ffmpeg 를 못 찾으니 흔한 자리를 덧붙임. vn-render 도 이 PATH 를 물려받음
fn widen_path() {
    let extra: &[&str] = if cfg!(windows) { &[] } else { &["/opt/homebrew/bin", "/usr/local/bin"] };
    let bundled: &[&str] =
        if cfg!(windows) { &["tools", "tools/exiftool", "tools/libheif"] } else { &["../Helpers", "../Resources/exiftool"] };
    let exe_dir = std::env::current_exe().ok().and_then(|e| e.parent().map(Path::to_path_buf));
    let cur = std::env::var_os("PATH").unwrap_or_default();
    let mut parts: Vec<_> = std::env::split_paths(&cur).collect();
    if let Some(d) = exe_dir {
        let found: Vec<_> = bundled.iter().map(|b| d.join(b)).filter(|p| p.is_dir()).collect();
        parts.splice(0..0, found);
    }
    for e in extra {
        if !parts.iter().any(|p| p == Path::new(e)) {
            parts.push(e.into());
        }
    }
    if let Ok(p) = std::env::join_paths(parts) {
        std::env::set_var("PATH", p);
    }
}

/// 명령 결과: 그림 같은 큰 것은 바이트 그대로
pub enum Out {
    Json(Value),
    Bytes(Vec<u8>),
}

fn arg<T: DeserializeOwned>(a: &Value, k: &str) -> Res<T> {
    serde_json::from_value(a.get(k).cloned().unwrap_or(Value::Null)).map_err(|e| format!("{k}: {e}"))
}

fn js(v: impl serde::Serialize) -> Res<Out> {
    serde_json::to_value(v).map(Out::Json).map_err(|e| e.to_string())
}

/// 화면 명령 하나(앱 = Tauri `call`, 서버 = POST /api/call/<명령>). a = 인자 JSON
pub fn dispatch(st: &Ctx, cmd: &str, a: &Value) -> Res<Out> {
    match cmd {
        "open_source" => js(open::open_source(st, arg(a, "path")?, arg(a, "settings")?)?),
        "open_pic" => open::open_pic(st, arg(a, "gen")?).map(Out::Bytes),
        "close_source" => js(open::close_source(st)),
        "resume" => js(open::resume(st)),
        "scan_all" => js(open::scan_all(st, arg(a, "settings")?)?),
        "scan_stop" => {
            open::scan_stop(st);
            js(())
        }
        "preview_region" => open::region_bytes(st, serde_json::from_value(a.clone()).map_err(|e| e.to_string())?).map(Out::Bytes),
        "thumbs" => open::thumbs(st).map(Out::Bytes),
        "cells_at" => js(open::cells_at(st, arg(a, "t")?)?),
        "flicker_for" => js(open::flicker_for(st, arg(a, "settings")?)?),
        "sky_overlay" => sky::sky_overlay(st, arg(a, "w")?).map(Out::Bytes),
        "sky_paint" => js(sky::sky_paint(st, arg(a, "dabs")?)?),
        "sky_undo" => js(sky::sky_undo(st, arg(a, "redo")?)?),
        "sky_hist" => js(with_session(st, |s| Ok(s.sky_hist()))?),
        "sky_find" => js(sky::sky_find(st, arg(a, "t")?)?),
        "sky_motion" => js(sky::sky_motion(st, arg(a, "t")?)?),
        "schema" => js(open::schema()?),
        "system_info" => js(open::system_info()),
        "check_settings" => js(open::check_settings(st, arg(a, "settings")?)?),
        "job_list" => js(queue::job_list(st)),
        "job_add" => js(queue::job_add(st, arg(a, "job")?)?),
        "job_act" => js(queue::job_act(st, arg(a, "id")?, arg(a, "act")?)?),
        "job_move" => js(queue::job_move(st, arg(a, "id")?, arg(a, "to")?)?),
        "read_jpg" => queue::read_jpg(st, arg(a, "path")?).map(Out::Bytes),
        "auto_target" => js(auto::auto_target()),
        "auto_log" => {
            auto::auto_log(arg(a, "line")?);
            js(())
        }
        "noise_profiles" => js(noise::noise_profiles(st, arg(a, "t")?, arg(a, "settings")?, arg(a, "boxes")?)?),
        "noise_spots" => noise::noise_spots(st, arg(a, "t")?, arg(a, "settings")?).map(Out::Bytes),
        "noise_fix" => js(noise::noise_fix(st, arg(a, "data")?)?),
        "noise_write" => js(noise::noise_write(st, arg(a, "data")?, arg(a, "meta")?, arg(a, "path")?)?),
        "noise_read" => js(noise::noise_read(arg(a, "path")?)?),
        "transport" => js(open::transport(st)),
        "list_dir" => js(server::list_dir(arg(a, "path")?)?),
        _ => Err(vn::t!("모르는 명령: {cmd}", "Unknown command: {cmd}")),
    }
}

#[tauri::command]
async fn call(st: State<'_, Ctx>, cmd: String, args: Value) -> Res<Response> {
    let st = st.inner().clone();
    let out = tauri::async_runtime::spawn_blocking(move || dispatch(&st, &cmd, &args))
        .await
        .map_err(|e| vn::t!("작업 스레드 오류: {e}", "Worker thread error: {e}"))??;
    Ok(match out {
        Out::Json(v) => Response::new(v.to_string()),
        Out::Bytes(b) => Response::new(b),
    })
}

/// 한 컴퓨터에선 앱·서버 중 하나만(같은 앱 자료·작업 줄을 씀). 쥔 쪽이 꺼지면(죽어도) 운영체제가 풂
fn hold(data: &Path) -> Res<std::fs::File> {
    let file = data.join("running.lock");
    let err = |e: std::io::Error| format!("{}: {e}", file.display());
    std::fs::create_dir_all(data).map_err(err)?;
    let f = std::fs::OpenOptions::new().create(true).truncate(false).write(true).open(&file).map_err(err)?;
    match f.try_lock() {
        Ok(()) => Ok(f),
        Err(std::fs::TryLockError::WouldBlock) => Err(vn::lang::tr(
            "밤결이 이미 켜져 있습니다(앱 또는 서버). 그쪽을 끈 뒤 다시 켜세요.",
            "Bamgyeol is already running (app or server). Quit it, then start again.",
        )
        .into()),
        Err(std::fs::TryLockError::Error(e)) => Err(err(e)),
    }
}

/// 앱·서버 시작 준비: 엔진 판 확인(다르면 계산이 엉뚱하게 됨 — 아무것도 하기 전에 멈춤) → 하나만 켜기 → 계산 스레드 수
fn start(data: &Path) -> Res<std::fs::File> {
    engine::check_abi()?;
    let lock = hold(data)?;
    engine::set_threads(vn::render::cpu_count());
    Ok(lock)
}

fn main() {
    vn::lang::ko(); // 언어를 VN_LANG 에 적어 둠(vn-render·C++ 코어가 같은 언어)
    widen_path();
    let context = tauri::generate_context!();
    if std::env::args().any(|a| a == "--server") {
        return server::main(context);
    }
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .plugin(tauri_plugin_opener::init())
        .setup(|app| {
            let data = app.path().app_data_dir()?;
            match start(&data) {
                Ok(lock) => {
                    std::mem::forget(lock); // 앱이 끝날 때까지 쥠
                    util::set_log(data.join("app.log"));
                }
                Err(e) => {
                    let h = app.handle().clone();
                    app.dialog().message(e).title(vn::lang::tr("밤결", "Bamgyeol")).show(move |_| h.exit(1));
                    return Ok(());
                }
            }
            let h = app.handle().clone();
            let st = App::new(
                data,
                Box::new(move |ev, v| {
                    let _ = h.emit(ev, v);
                }),
            );
            if cfg!(windows) || std::env::var("VN_APP_WS").as_deref() == Ok("1") {
                let _ = st.ws.set(ws::start(st.clone())?);
            }
            app.manage(st);
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![call])
        .run(context)
        .expect("앱 실행 실패");
}
