//! `Bamgyeol --server [--port N]`: 창 없이 뒤에서 돌고, 같은 화면을 다른 기기 브라우저로(http://이 컴퓨터:7480).
//! 화면 파일 = 앱 안에 든 것. 명령 = POST /api/call/<명령>(본문 = 인자 JSON) → JSON 또는 바이트,
//! 소식 = GET /api/events?since=N(새 소식이 올 때까지 최대 25초 기다림 — 프록시·테일스케일에서도 그냥 HTTP).
//! 열쇠(로그인) 없음: 내부망·테일스케일 전용. 다른 웹 페이지가 명령을 못 보내게 /api 는 X-Bamgyeol 머리글이 있어야 받음.
use std::collections::{HashMap, VecDeque};
use std::io::Read;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Condvar, Mutex, PoisonError};
use std::time::{Duration, Instant};

use serde_json::{json, Value};
use tiny_http::{Header, Request, Response};

use crate::util::{lock, say, set_log};
use crate::{dispatch, start, App, Ctx, Out, Res};

const PORT: u16 = 7480;
const WAIT: Duration = Duration::from_secs(25);
const KEEP: usize = 512; // 늦게 묻는 화면을 위해 들고 있는 소식 수
const MAX_BODY: usize = 64 << 20; // 가장 큰 본문 = 긴 붓질(자국마다 숫자 4개) — 넉넉히
const MAX_BUSY: usize = 64; // 동시에 처리하는 요청 상한(화면 하나 = 소식 기다리기 1 + 명령 몇 개). 넘으면 503 — 같은 망에서 연결을 쏟아 스레드를 바닥내지 못하게

type Files = HashMap<String, Vec<u8>>;

/// 처리 중인 요청 하나(떨어지면 — panic 이어도 — 수를 돌려줌)
struct Busy(Arc<AtomicUsize>);

impl Drop for Busy {
    fn drop(&mut self) {
        self.0.fetch_sub(1, Ordering::SeqCst);
    }
}

/// 상한 안이면 자리 하나를 잡음
fn admit(busy: &Arc<AtomicUsize>) -> Option<Busy> {
    if busy.fetch_add(1, Ordering::SeqCst) >= MAX_BUSY {
        busy.fetch_sub(1, Ordering::SeqCst);
        return None;
    }
    Some(Busy(busy.clone()))
}

/// 소식 줄: 번호 붙여 쌓고, 기다리는 화면들을 깨움
#[derive(Default)]
struct Hub {
    q: Mutex<(u64, VecDeque<(u64, Value)>)>,
    cv: Condvar,
}

impl Hub {
    fn push(&self, ev: &str, p: Value) {
        let mut g = lock(&self.q);
        g.0 += 1;
        let n = g.0;
        g.1.push_back((n, json!({"ev": ev, "p": p})));
        if g.1.len() > KEEP {
            g.1.pop_front();
        }
        self.cv.notify_all();
    }

    /// since 뒤 소식(없으면 올 때까지). since 없음 = 지금 번호만(처음 접속), since 가 더 크면 = 서버가 다시 켜짐 → 바로 돌려줌
    fn wait(&self, since: Option<u64>) -> (u64, Vec<Value>) {
        let end = Instant::now() + WAIT;
        let mut g = lock(&self.q);
        loop {
            let last = g.0;
            match since {
                Some(s) if s < last => return (last, g.1.iter().filter(|e| e.0 > s).map(|e| e.1.clone()).collect()),
                Some(s) if s == last => {}
                _ => return (last, vec![]),
            }
            let left = end.saturating_duration_since(Instant::now());
            if left.is_zero() {
                return (last, vec![]);
            }
            g = self.cv.wait_timeout(g, left).unwrap_or_else(PoisonError::into_inner).0;
        }
    }
}

/// 드라이브 글자들. 하나씩 열어 보지 않음 — 끊긴 네트워크 드라이브는 여는 데 오래 걸림
#[cfg(windows)]
fn drives() -> Vec<PathBuf> {
    extern "system" {
        fn GetLogicalDrives() -> u32;
    }
    let bits = unsafe { GetLogicalDrives() };
    ('A'..='Z').enumerate().filter(|(i, _)| bits >> i & 1 == 1).map(|(_, c)| PathBuf::from(format!("{c}:\\"))).collect()
}

#[cfg(not(windows))]
fn drives() -> Vec<PathBuf> {
    let mut v: Vec<PathBuf> =
        std::fs::read_dir("/Volumes").map(|rd| rd.flatten().map(|e| e.path()).collect()).unwrap_or_default();
    v.push("/".into());
    v
}

/// 서버 드라이브 훑기(원격 화면의 고르기 창). path 없음 = 맨 위(집 + 드라이브들), "~" = 집
pub fn list_dir(path: Option<String>) -> Res<Value> {
    let entry = |name: String, p: &Path| json!({"name": name, "path": p.display().to_string()});
    let home = dirs::home_dir();
    let path = match path.as_deref() {
        Some("~") => home.as_ref().map(|h| h.display().to_string()),
        _ => path,
    };
    let Some(p) = path else {
        let roots: Vec<PathBuf> = home.into_iter().chain(drives()).collect();
        let dirs: Vec<Value> = roots.iter().map(|r| entry(r.display().to_string(), r)).collect();
        return Ok(json!({"path": null, "parent": null, "sep": std::path::MAIN_SEPARATOR_STR, "dirs": dirs, "files": []}));
    };
    let rd = std::fs::read_dir(&p).map_err(|e| format!("{p}: {e}"))?;
    let (mut dirs, mut files) = (vec![], vec![]);
    for e in rd.flatten() {
        let name = e.file_name().to_string_lossy().into_owned();
        if name.starts_with('.') || name.starts_with('$') {
            continue; // 숨김·윈도우 시스템 폴더
        }
        let path = e.path();
        // 종류는 목록과 같이 옴(윈도우) — 항목마다 다시 묻지 않음. 바로 가기·연결점만 따라가 봄
        let is_dir = match e.file_type() {
            Ok(t) if !t.is_symlink() => t.is_dir(),
            _ => path.is_dir(),
        };
        if is_dir { &mut dirs } else { &mut files }.push((name.to_lowercase(), entry(name, &path)));
    }
    dirs.sort_by(|a, b| a.0.cmp(&b.0));
    files.sort_by(|a, b| a.0.cmp(&b.0));
    let parent = Path::new(&p).parent().map(|q| q.display().to_string());
    Ok(json!({"path": p, "parent": parent, "sep": std::path::MAIN_SEPARATOR_STR,
              "dirs": dirs.into_iter().map(|d| d.1).collect::<Vec<_>>(), "files": files.into_iter().map(|f| f.1).collect::<Vec<_>>()}))
}

/// 앱 안에 든 화면 파일(압축 풀어 둠). 개발 빌드(`cargo tauri build` 아님)는 비어 있음
fn files(c: &tauri::Context<tauri::Wry>) -> Files {
    let a = c.assets();
    let keys: Vec<String> = a.iter().map(|(k, _)| k.into_owned()).collect();
    keys.into_iter()
        .filter_map(|k| {
            let b = a.get(&tauri::utils::assets::AssetKey::from(k.as_str()))?.into_owned();
            Some((k, b))
        })
        .collect()
}

fn mime(p: &str) -> &'static str {
    match p.rsplit('.').next() {
        Some("html") => "text/html; charset=utf-8",
        Some("js") => "text/javascript",
        Some("css") => "text/css",
        Some("woff2") => "font/woff2",
        Some("svg") => "image/svg+xml",
        Some("png") => "image/png",
        Some("jpg") => "image/jpeg",
        Some("ico") => "image/x-icon",
        Some("json") => "application/json",
        _ => "application/octet-stream",
    }
}

fn typed(b: impl Into<Vec<u8>>, ty: &str) -> Response<std::io::Cursor<Vec<u8>>> {
    Response::from_data(b.into()).with_header(Header::from_bytes("Content-Type", ty).unwrap())
}

/// 명령 본문(MAX_BODY 까지). 열쇠가 없어 같은 망 누구나 보내므로 큰 본문으로 메모리를 채우지 못하게
fn read_body(req: &mut Request) -> Res<Vec<u8>> {
    let mut body = Vec::new();
    req.as_reader().take(MAX_BODY as u64 + 1).read_to_end(&mut body).map_err(|e| e.to_string())?;
    if body.len() > MAX_BODY {
        return Err(vn::t!("명령 본문이 너무 큽니다({}MB 넘음)", "Command body is too large (over {}MB)", MAX_BODY >> 20));
    }
    Ok(body)
}

fn serve(st: &Ctx, hub: &Hub, files: &Files, mut req: Request) {
    let url = req.url().to_string();
    let (path, query) = url.split_once('?').unwrap_or((&url, ""));
    let api = path.starts_with("/api/");
    if api && !req.headers().iter().any(|h| h.field.equiv("X-Bamgyeol")) {
        let _ = req.respond(
            typed(vn::lang::tr("X-Bamgyeol 머리글이 없습니다", "Missing X-Bamgyeol header"), "text/plain; charset=utf-8")
                .with_status_code(403),
        );
        return;
    }
    let res = if let Some(cmd) = path.strip_prefix("/api/call/") {
        let args = read_body(&mut req).and_then(|body| {
            if body.is_empty() {
                Ok(json!({}))
            } else {
                serde_json::from_slice(&body).map_err(|e| vn::t!("인자 형식 오류: {e}", "Argument format error: {e}"))
            }
        });
        match args.and_then(|a| dispatch(st, cmd, &a)) {
            Ok(Out::Json(v)) => typed(v.to_string(), "application/json"),
            Ok(Out::Bytes(b)) => typed(b, "application/octet-stream"),
            Err(e) => typed(e, "text/plain; charset=utf-8").with_status_code(500),
        }
    } else if path == "/api/events" {
        let since = query.strip_prefix("since=").and_then(|s| s.parse().ok());
        let (last, ev) = hub.wait(since);
        typed(json!({"last": last, "ev": ev}).to_string(), "application/json")
    } else {
        let key = if path == "/" { "/index.html" } else { path };
        match files.get(key) {
            Some(b) => typed(b.clone(), mime(key)),
            None if files.is_empty() => typed(
                vn::lang::tr(
                    "화면 파일이 없습니다 — cargo tauri build 로 만든 앱에서 켜세요",
                    "No UI files. Start the server from an app built with cargo tauri build",
                ),
                "text/plain; charset=utf-8",
            )
            .with_status_code(404),
            None => typed(vn::lang::tr("없음", "Not found"), "text/plain; charset=utf-8").with_status_code(404),
        }
    };
    let _ = req.respond(res);
}

/// 다른 기기가 칠 주소(밖으로 나가는 길의 내 주소 — UDP 연결은 아무것도 안 보냄)
fn lan_ip() -> String {
    std::net::UdpSocket::bind("0.0.0.0:0")
        .and_then(|s| {
            s.connect("8.8.8.8:80")?;
            s.local_addr()
        })
        .map(|a| a.ip().to_string())
        .unwrap_or_else(|_| vn::lang::tr("이 컴퓨터 주소", "this computer's address").into())
}

pub fn main(context: tauri::Context<tauri::Wry>) {
    let Some(data) = dirs::data_dir().map(|d| d.join(&context.config().identifier)) else {
        eprintln!("{}", vn::lang::tr("앱 자료 폴더를 못 찾았습니다", "Couldn't find the app data folder"));
        std::process::exit(1);
    };
    set_log(data.join("server.log"));
    let fail = |msg: String| -> ! {
        say(&msg);
        std::process::exit(1);
    };
    let _lock = start(&data).unwrap_or_else(|e| fail(e));
    let args: Vec<String> = std::env::args().collect();
    let port = match args.iter().position(|a| a == "--port").map(|i| args.get(i + 1).and_then(|p| p.parse::<u16>().ok())) {
        None => PORT,
        Some(Some(p)) => p,
        Some(None) => {
            fail(vn::lang::tr("--port 뒤에 포트 번호(1~65535)를 쓰세요", "Put a port number (1-65535) after --port").into())
        }
    };
    let files = Arc::new(files(&context));
    let hub = Arc::new(Hub::default());
    let h = hub.clone();
    let st = App::new(data.clone(), Box::new(move |ev, v| h.push(ev, v)));
    let http = tiny_http::Server::http(("0.0.0.0", port))
        .unwrap_or_else(|e| fail(vn::t!("포트 {port} 를 못 열었습니다: {e}", "Couldn't open port {port}: {e}")));
    say(&vn::t!(
        "밤결 서버 켬: http://{}:{port} (화면 파일 {}개)",
        "Bamgyeol server on: http://{}:{port} ({} UI files)",
        lan_ip(),
        files.len()
    ));
    let busy = Arc::new(AtomicUsize::new(0));
    for req in http.incoming_requests() {
        let Some(slot) = admit(&busy) else {
            let _ = req.respond(
                typed(
                    vn::lang::tr("서버가 바쁩니다. 잠시 뒤 다시 하세요", "The server is busy. Try again in a moment"),
                    "text/plain; charset=utf-8",
                )
                .with_status_code(503),
            );
            continue;
        };
        let (st, hub, files) = (st.clone(), hub.clone(), files.clone());
        std::thread::spawn(move || {
            let _slot = slot;
            serve(&st, &hub, &files, req);
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hub_wait() {
        let hub = Hub::default();
        hub.push("jobs", json!(1));
        hub.push("scan", json!(2));
        assert_eq!(hub.wait(None), (2, vec![])); // 처음 접속: 지금 번호만
        let (last, ev) = hub.wait(Some(1));
        assert_eq!((last, ev), (2, vec![json!({"ev": "scan", "p": 2})]));
        assert_eq!(hub.wait(Some(9)), (2, vec![])); // 서버가 다시 켜짐: 기다리지 않음
        let t = Instant::now();
        std::thread::scope(|s| {
            s.spawn(|| {
                std::thread::sleep(Duration::from_millis(100));
                hub.push("strip", json!(3));
            });
            assert_eq!(hub.wait(Some(2)).1, vec![json!({"ev": "strip", "p": 3})]);
            // 새 소식이 올 때까지 기다림
        });
        assert!(t.elapsed() < WAIT);
    }

    #[test]
    fn busy_cap() {
        let busy = Arc::new(AtomicUsize::new(0));
        let mut held: Vec<Busy> = (0..MAX_BUSY).map(|_| admit(&busy).unwrap()).collect();
        assert!(admit(&busy).is_none()); // 꽉 참
        assert_eq!(busy.load(Ordering::SeqCst), MAX_BUSY); // 거절은 수를 안 늘림
        held.pop();
        assert!(admit(&busy).is_some()); // 하나 끝나면 다시 받음
        drop(held);
        assert_eq!(busy.load(Ordering::SeqCst), 0);
    }

    #[test]
    fn list_dir_sorted() {
        let d = std::env::temp_dir().join(format!("vn_list_dir_{}", std::process::id()));
        for sub in ["b", "A", ".hide"] {
            std::fs::create_dir_all(d.join(sub)).unwrap();
        }
        for f in ["z.mov", "a.json"] {
            std::fs::write(d.join(f), b"").unwrap();
        }
        let v = list_dir(Some(d.display().to_string())).unwrap();
        let names =
            |k: &str| v[k].as_array().unwrap().iter().map(|e| e["name"].as_str().unwrap().to_string()).collect::<Vec<_>>();
        assert_eq!(names("dirs"), ["A", "b"]);
        assert_eq!(names("files"), ["a.json", "z.mov"]);
        assert_eq!(v["parent"], json!(d.parent().unwrap().display().to_string()));
        assert!(list_dir(None).unwrap()["dirs"].as_array().is_some_and(|r| !r.is_empty()));
        assert_eq!(list_dir(Some("~".into())).unwrap()["path"], json!(dirs::home_dir().unwrap().display().to_string()));
        std::fs::remove_dir_all(&d).unwrap();
    }
}
