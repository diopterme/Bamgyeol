//! 원본 열기·훑기·미리보기 명령
use std::sync::atomic::{AtomicUsize, Ordering};

use serde_json::{json, Value};
use vn::engine::{self, Settings};
use vn::source::Source;

use super::with_session;
use crate::session::{self, Session};
use crate::util::{framed, lock, say, write_atomic};
use crate::{jobs, App, Ctx, Res};

/// 원본 열기: 정보는 바로 돌려주고, 보는 장(가운데) 근처 훑기·하늘 지도는 뒤에서(진행은 "scan" 소식)
pub fn open_source(st: &Ctx, path: String, settings: Value) -> Res<Value> {
    let my = st.gen.fetch_add(1, Ordering::SeqCst) + 1;
    *lock(&st.session) = None; // 앞 원본의 장들을 먼저 놓음
    let src = Source::open(&path)?;
    if st.gen.load(Ordering::SeqCst) != my {
        return Err(vn::lang::tr("그만둠", "Cancelled").into()); // 살펴보는 동안 그만두기·다른 것 열기
    }
    let mut info = session::info_json(&path, &src);
    info["gen"] = my.into();
    let s = session::settings_for(&src, &settings)?;
    let st = st.clone();
    std::thread::spawn(move || open_behind(&st, my, &path, src, &s));
    Ok(info)
}

/// 여는 뒤쪽 일: 가운데 장 그림 → 근처 훑기·하늘 지도로 미리보기 세션 → 장면 줄 그림. 다른 것을 열면(gen 바뀜) 그만둠
fn open_behind(st: &App, my: u64, path: &str, src: Source, s: &Settings) {
    let stop = || st.gen.load(Ordering::SeqCst) != my;
    let emit = |mut v: Value| {
        v["gen"] = my.into();
        st.send("scan", v);
    };
    let mid = src.info().frames / 2; // 화면이 처음 보는 장(App.tsx openPath)
                                     // 무엇을 여는지 먼저 보이게: 가운데 장 그림부터(영상은 줄여 풀고, 큰 사진은 한 장 풀기)
    match session::picture(&src, mid, session::PIC_W) {
        Ok((h, w, rgb)) if !stop() => {
            *lock(&st.pic) = Some((my, h, w, rgb));
            emit(json!({"step": "pic"}));
        }
        Ok(_) => return,
        Err(e) => say(&format!("가운데 장 그림 실패: {e}")),
    }
    let res =
        Session::build(path, src, s, mid, &|step, done, total| emit(json!({"step": step, "done": done, "total": total})), &stop);
    if stop() {
        return;
    }
    match res {
        Ok(sess) => {
            let fl = sess.flicker_json();
            *lock(&st.session) = Some(sess);
            emit(json!({"step": "ready", "flicker": fl}));
        }
        Err(e) => return emit(json!({"step": "error", "text": e})),
    }
    // 장면 줄 그림은 미리보기가 뜬 뒤에(첫 미리보기를 늦추지 않게). 원본은 세션이 들고 있어 따로 엶(scan_all 과 같음)
    match Source::open(path).and_then(|src| session::strip(&src, &stop)) {
        Ok((h, w, ks, rgb)) if !stop() => {
            *lock(&st.strip) = Some((my, h, w, ks, rgb));
            st.send("strip", json!({"gen": my}));
        }
        Ok(_) => {}
        Err(e) => say(&format!("장면 줄 그림 실패: {e}")),
    }
}

/// 열기 화면 큰 그림(gen 것): 앞 8바이트 = 높이·폭(u32 LE), 뒤 = RGB
pub fn open_pic(st: &Ctx, gen: u64) -> Res<Vec<u8>> {
    let g = lock(&st.pic);
    let (_, h, w, rgb) = g.as_ref().filter(|p| p.0 == gen).ok_or(vn::lang::tr("그림이 없습니다", "No picture"))?;
    Ok(framed(&[*h, *w], rgb))
}

/// 연 원본 닫기·여는 중 그만두기: gen 을 늘려 뒤에서 하던 훑기를 멈추고 장들을 놓음 → 새 gen
pub fn close_source(st: &Ctx) -> u64 {
    let my = st.gen.fetch_add(1, Ordering::SeqCst) + 1;
    *lock(&st.session) = None;
    *lock(&st.pic) = None;
    *lock(&st.strip) = None;
    my
}

/// 새로고침·다시 접속: 열려 있는 원본을 다시 열지 않고 그대로 이어 씀(하늘 붓칠·되돌리기·훑은 값 그대로). 열린 것이 없으면 null
pub fn resume(st: &Ctx) -> Value {
    let gen = st.gen.load(Ordering::SeqCst);
    let g = lock(&st.session);
    let Some(s) = g.as_ref() else { return Value::Null };
    let mut info = session::info_json(&s.path, &s.src);
    info["gen"] = gen.into();
    json!({"info": info, "flicker": s.flicker_json(), "sky": s.sky_hist(), "scanning": st.full_gen.load(Ordering::SeqCst) == gen})
}

/// 밝기 먼저 훑기: 원본 전체를 뒤에서 작게 훑음(진행은 "fullscan" 소식) → 끝나면 미리보기 깜빡임을 전체로 잰 값으로 바꾸고
/// 장면 줄 그림·밝기 그래프가 생김. 훑은 밝기는 앱 자료 폴더에 두어 작업 줄 렌더가 다시 훑지 않게
pub fn scan_all(st: &Ctx, settings: Value) -> Res<()> {
    let my = st.gen.load(Ordering::SeqCst);
    let (path, s) = with_session(st, |sess| Ok((sess.path.clone(), session::settings_for(&sess.src, &settings)?)))?;
    if st.full_gen.swap(my, Ordering::SeqCst) == my {
        return Ok(()); // 이미 훑는 중
    }
    let run = st.scan_run.load(Ordering::SeqCst);
    let st = st.clone();
    std::thread::spawn(move || scan_behind(&st, my, run, &path, &s));
    Ok(())
}

/// 전체 훑기 뒤쪽 일. 다른 것을 열거나(gen) 깜빡임 재기를 그만두면(scan_run) 멈춤
fn scan_behind(st: &App, my: u64, run: u64, path: &str, s: &Settings) {
    let stopped = || st.scan_run.load(Ordering::SeqCst) != run;
    let stop = || st.gen.load(Ordering::SeqCst) != my || stopped();
    let emit = |mut v: Value| {
        v["gen"] = my.into();
        st.send("fullscan", v);
    };
    let last = AtomicUsize::new(usize::MAX);
    let res = Source::open(path).and_then(|src| {
        session::scan(&src, &stop, &|done, total| {
            // 1% 마다만 알림
            let pct = done * 100 / total.max(1);
            if last.swap(pct, Ordering::Relaxed) != pct {
                emit(json!({"step": "luma", "done": done, "total": total}));
            }
        })
    });
    let res = res.and_then(|scan| {
        match save_lumas(st, path, &scan) {
            Ok(f) => *lock(&st.lumas) = Some((path.to_string(), f)),
            Err(e) => say(&format!("훑은 밝기 저장 실패(렌더가 다시 훑음): {e}")),
        }
        let mut g = lock(&st.session);
        match g.as_mut() {
            Some(sess) if !stop() => sess.install_scan(scan, s).map(|_| sess.flicker_json()),
            _ => Err(vn::lang::tr("그만둠", "Cancelled").into()),
        }
    });
    if !stopped() {
        let _ = st.full_gen.compare_exchange(my, 0, Ordering::SeqCst, Ordering::SeqCst);
    }
    if stop() {
        return;
    }
    match res {
        Ok(fl) => emit(json!({"step": "done", "flicker": fl})),
        Err(e) => emit(json!({"step": "error", "text": e})),
    }
}

/// 깜빡임 재기 그만두기: 하던 전체 훑기를 멈추고 다시 누를 수 있게(원본·미리보기는 그대로)
pub fn scan_stop(st: &Ctx) {
    st.scan_run.fetch_add(1, Ordering::SeqCst);
    st.full_gen.store(0, Ordering::SeqCst);
}

/// 전체 훑기 밝기 → 앱 자료 폴더 scan/lumas_<원본 표 해시>.npy([장 수, 높이, 폭], jobs::lumas_file). 가장 최근 원본 것만 둠(긴 사진 묶음이면 GB 단위).
/// 이름에 원본을 넣어, 지운 앞 원본 파일을 기다리던 작업은 못 찾고 다시 훑음(다른 원본 밝기를 쓰지 않음)
fn save_lumas(st: &App, path: &str, sc: &session::Scan) -> Res<String> {
    let file = jobs::lumas_file(&st.data, path).ok_or("원본 정보를 못 읽음")?;
    let dir = file.parent().ok_or("밝기 자리")?.to_path_buf();
    std::fs::create_dir_all(&dir).map_err(|e| format!("{}: {e}", dir.display()))?;
    jobs::prune_lumas(&st.data, &file);
    write_atomic(&file, |p| vn::npy::write(&p.display().to_string(), &[sc.t, sc.sh, sc.sw], &sc.lumas))?;
    Ok(file.display().to_string())
}

#[derive(serde::Deserialize)]
pub struct RegionReq {
    t: usize,
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    down: i32,
    settings: Option<Value>,
    hdr: Option<bool>,
    full: Option<bool>,  // 큰 원본도 원래 크기로(아니면 4K 이하로 줄여 빠르게)
    rough: Option<bool>, // 원래 크기로 보는 중 먼저 보일 대략 그림(빠른 크기, 원래 크기 세션은 세워 둠)
    avif: Option<bool>,  // hdr 을 AVIF 파일로(WebGPU 없는 원격 화면)
}

/// 미리보기 영역 바이트: 앞 24바이트 = 높이·폭 + 그림이 덮는 원래 크기 영역 x·y·w·h(u32 LE), 뒤 = RGBA 8비트(hdr 면 RGBA
/// 반정밀 실수, hdr + avif 면 HDR AVIF 파일). settings 가 null 이면 원본
pub fn region_bytes(st: &App, r: RegionReq) -> Res<Vec<u8>> {
    with_session(st, |sess| {
        let s = r.settings.as_ref().map(|v| session::settings_for(&sess.src, v)).transpose()?;
        if let Some(s) = &s {
            engine::set_gpu(s.get("device") != "cpu");
        }
        let (hdr, full, rough) = (r.hdr.unwrap_or(false), r.full.unwrap_or(false), r.rough.unwrap_or(false));
        let rect = (r.x, r.y, r.w, r.h);
        let (px, oh, ow, (cx, cy, cw, ch)) = if hdr && r.avif.unwrap_or(false) {
            sess.region_avif(s.as_ref(), r.t, rect, r.down, full, rough)?
        } else {
            sess.region(s.as_ref(), r.t, rect, r.down, hdr, full, rough)?
        };
        Ok(framed(&[oh, ow, cx as usize, cy as usize, cw as usize, ch as usize], &px))
    })
}

/// 그림 나르는 길: {"kind": "ipc"} 또는 {"kind": "ws", "port", "token"} (VN_APP_WS=1 이면 맥에서도 ws — 시험용)
pub fn transport(st: &Ctx) -> Value {
    match st.ws.get() {
        Some((port, token)) => json!({"kind": "ws", "port": port, "token": token}),
        None => json!({"kind": "ipc"}),
    }
}

/// 장면 줄 그림: 앞 12바이트 = 그림 수 n·높이·폭(u32 LE), RGB n장, 끝에 각 그림의 장 번호(u32 LE n개).
/// 전체를 훑기 전엔 고르게 건너뛴 몇 장(아직 못 만들었으면 n = 0)
pub fn thumbs(st: &Ctx) -> Res<Vec<u8>> {
    let strip = lock(&st.strip);
    let quick = strip.as_ref().filter(|q| q.0 == st.gen.load(Ordering::SeqCst));
    with_session(st, |s| {
        let (ks, th, tw, px) = match (&s.full, quick) {
            (Some(sc), _) => (&sc.thumb_ks[..], sc.th, sc.tw, &sc.thumbs[..]),
            (None, Some((_, h, w, ks, rgb))) => (&ks[..], *h, *w, &rgb[..]),
            (None, None) => (&[][..], 0, 0, &[][..]),
        };
        let mut out = framed(&[ks.len(), th, tw], px);
        out.extend(ks.iter().flat_map(|&k| (k as u32).to_le_bytes()));
        Ok(out)
    })
}

pub fn cells_at(st: &Ctx, t: usize) -> Res<Value> {
    with_session(st, |s| Ok(json!({"gy": s.grid().0, "gx": s.grid().1, "v": s.cells_at(t)})))
}

/// 깜빡임 손잡이를 바꿨을 때: 다시 재고 그래프·칸 자료를 돌려줌
pub fn flicker_for(st: &Ctx, settings: Value) -> Res<Value> {
    with_session(st, |sess| {
        let s = session::settings_for(&sess.src, &settings)?;
        sess.ensure_flicker(&s)?;
        Ok(sess.flicker_json())
    })
}

pub fn check_settings(st: &Ctx, settings: Value) -> Res<()> {
    let g = lock(&st.session);
    match g.as_ref() {
        Some(s) => session::settings_for(&s.src, &settings).map(|_| ()),
        None => engine::Settings::from_json(&settings).map(|_| ()),
    }
}

pub fn schema() -> Res<Value> {
    serde_json::from_str(&engine::settings_schema()).map_err(|e| e.to_string())
}

pub fn system_info() -> Value {
    json!({"memory_gb": engine::total_memory_gb(), "gpu": engine::gpu_available(), "cpus": vn::render::cpu_count(),
           "renderer": jobs::renderer_exe().display().to_string(), "renderer_ok": jobs::renderer_exe().is_file(),
           "os": std::env::consts::OS})
}
