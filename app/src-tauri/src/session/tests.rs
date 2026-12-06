//! 세션 시험: 샘플이 없으면 건너뜀(VN_TEST_SRC·VN_TEST_OPEN 으로 다른 원본도). 시간은 cargo test --release -- --nocapture 로 봄
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Mutex;
use std::time::Instant;

use serde_json::json;
use vn::engine::{self, Settings};
use vn::source::Source;

use super::scan::STRIP;
use super::*;

const SAMPLE: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../../sample/video/noise_video.mov");

/// 시험 원본 경로(없으면 None = 건너뜀)
fn sample(env: Option<&str>) -> Option<String> {
    let path = env.and_then(|k| std::env::var(k).ok()).unwrap_or_else(|| SAMPLE.to_string());
    if std::path::Path::new(&path).exists() {
        return Some(path);
    }
    eprintln!("샘플 없음 → 건너뜀");
    None
}

fn mad(a: &[u8], b: &[u8]) -> f64 {
    a.iter().zip(b).map(|(x, y)| (*x as f64 - *y as f64).abs()).sum::<f64>() / a.len() as f64
}

/// 걸린 시간을 찍으며 f()
fn timed<T>(name: &str, f: impl FnOnce() -> T) -> T {
    let t0 = Instant::now();
    let v = f();
    println!("{name}: {:.2}초", t0.elapsed().as_secs_f64());
    v
}

/// 첫 샘플 4K 영상: 열기(근처만 훑기) → 원본·결과 영역 → 깜빡임 손잡이 바꿈 → 밝기 먼저 훑기(전체로 잰 값과 차이)
#[test]
fn open_scan_preview() {
    let Some(path) = sample(Some("VN_TEST_SRC")) else { return };
    let path = &path;
    engine::set_threads(vn::render::cpu_count());
    engine::set_gpu(std::env::var("VN_TEST_GPU").as_deref() != Ok("0"));
    let src = Source::open(path).unwrap();
    let base = settings_for(&src, &json!({})).unwrap();
    let mid = src.info().frames / 2;
    let t0 = Instant::now();
    let mut s =
        Session::build(path, src, &base, mid, &|st, _, _| println!("  {st} {:.1}초", t0.elapsed().as_secs_f64()), &|| false)
            .unwrap();
    println!(
        "열기(근처 {}장 훑기·깜빡임·하늘) {:.1}초, 카메라 움직임 {}",
        s.near.lumas.len(),
        t0.elapsed().as_secs_f64(),
        s.moves
    );
    assert!(s.full.is_none() && s.flicker_json()["means"].as_array().unwrap().is_empty());
    let fl = settings_for(&s.src, &json!({"flicker_cells": 20})).unwrap();
    first_regions(&mut s, &base, &fl, mid);
    a_b_flicker(&mut s, path, &base, &fl, mid);
    if s.fast > 1 {
        fast_vs_full(&mut s, &base, &fl, mid);
    }
    whole_scan(&mut s, &base, mid);
}

/// 원본·결과·B(칸 수 20) 영역, HDR 영역
fn first_regions(s: &mut Session, base: &Settings, fl: &Settings, mid: usize) {
    let (w, h) = (s.src.info().width as i32, s.src.info().height as i32);
    let (o, oh, ow, _) = timed("원본 장 전체 1/4", || s.region(None, mid, (0, 0, w, h), 4, false, true, false).unwrap());
    assert_eq!((oh, ow), (h as usize / 4, w as usize / 4));
    assert_eq!(o.len(), oh * ow * 4);
    let (a, _, _, _) =
        timed("결과 장 전체 1/4(처음)", || s.region(Some(base), mid, (0, 0, w, h), 4, false, true, false).unwrap());
    assert_ne!(a, o);
    let (b, _, _, _) = timed("칸 수 20 으로 영역 1024×576", || {
        s.region(Some(fl), mid, (1024, 512, 1024, 576), 1, false, true, false).unwrap()
    });
    assert_eq!(b.len(), 1024 * 576 * 4);
    let (gy, gx) = engine::flicker_grid(s.near.dims.0, s.near.dims.1, fl).unwrap();
    assert_ne!(s.grid(), (gy, gx), "B 로 본 것은 그래프·칸 겹쳐 보기(A)를 안 바꿈");
    s.ensure_flicker(fl).unwrap();
    assert_eq!((gx, s.cells_at(mid).len()), (20, gy * gx));
    s.ensure_flicker(base).unwrap();
    let (hd, hh, hw, _) =
        timed("HDR 영역 1024×576", || s.region(Some(fl), mid, (1024, 512, 1024, 576), 1, true, true, false).unwrap());
    assert_eq!(hd.len(), hh * hw * 8);
    let px: Vec<f32> = hd.chunks_exact(2).map(|b| half::f16::from_le_bytes([b[0], b[1]]).to_f32()).collect();
    let peak = px.chunks_exact(4).map(|p| p[0].max(p[1]).max(p[2])).fold(0f32, f32::max);
    println!("HDR 영역 가장 밝은 값(확장 sRGB, 1 = 보통 흰색) {peak:.2}");
    assert!(px.iter().all(|v| v.is_finite()));
}

/// 다음 장(겹치는 앞뒤 장은 깜빡임 고친 것·별 자리를 다시 씀), A/B 깜빡임 손잡이 다름 → 오가기 + 처음부터 만든 세션과 같은 값
fn a_b_flicker(s: &mut Session, path: &str, base: &Settings, fl: &Settings, mid: usize) {
    let full = (0, 0, s.src.info().width as i32, s.src.info().height as i32);
    let a1 = timed("다음 장 결과 1/4", || s.region(Some(base), mid + 1, full, 4, false, true, false).unwrap().0);
    let b1 = timed("B(칸 수 20) 결과 1/4", || s.region(Some(fl), mid + 1, full, 4, false, true, false).unwrap().0);
    let (a2, b2) = timed("A↔B 다시 오가기", || {
        (
            s.region(Some(base), mid + 1, full, 4, false, true, false).unwrap().0,
            s.region(Some(fl), mid + 1, full, 4, false, true, false).unwrap().0,
        )
    });
    assert!(a1 == a2 && b1 == b2 && a1 != b1);
    let src = Source::open(path).unwrap();
    let mut f = Session::build(path, src, fl, mid, &|_, _, _| {}, &|| false).unwrap();
    assert!(f.region(Some(fl), mid + 1, full, 4, false, true, false).unwrap().0 == b1, "B 가 B 의 깜빡임 값으로");
    assert!(f.region(Some(base), mid + 1, full, 4, false, true, false).unwrap().0 == a1);
}

/// 빠른 미리보기(4K 넘는 원본만): 시간 + 원래 크기 결과와의 차이(같은 크기로 받아 비교)
fn fast_vs_full(s: &mut Session, base: &Settings, fl: &Settings, mid: usize) {
    let full = (0, 0, s.src.info().width as i32, s.src.info().height as i32);
    let dd = 4 * s.fast as i32;
    println!("빠른 미리보기 = 1/{} 크기", s.fast);
    let w9 = settings_for(&s.src, &json!({"window": 9})).unwrap();
    let mut look = |name: &str, st: &Settings, t: usize, fast: bool| {
        timed(name, || s.region(Some(st), t, full, dd, false, !fast, false).unwrap().0)
    };
    let q = look("빠른 처음", base, mid, true);
    look("빠른 다음 장", base, mid + 1, true);
    look("빠른 장 수 9", &w9, mid + 1, true);
    look("빠른 깜빡임 칸 20", fl, mid + 1, true);
    let p = look("원래 크기(같은 장)", base, mid, false);
    let o = s.region(None, mid, full, dd, false, true, false).unwrap().0;
    // 대략 그림 먼저 → 원래 크기: 두 크기 세션을 같이 들고 있어 오가도 장을 다시 안 풂
    let q2 = timed("대략 그림(원래 크기 세션 세워 둠)", || {
        s.region(Some(base), mid, full, dd, false, false, true).unwrap().0
    });
    let p2 = timed("다시 원래 크기", || s.region(Some(base), mid, full, dd, false, true, false).unwrap().0);
    assert!(q2 == q && p2 == p, "오가도 같은 값");
    println!(
        "빠른 vs 원래 크기 평균 차 {:.2} (원본 vs 원래 크기 = 지운 양 {:.2}) → 지운 양의 {:.0}%",
        mad(&q, &p),
        mad(&o, &p),
        mad(&q, &p) / mad(&o, &p) * 100.0
    );
    let (ww, hh) = ((full.2 / dd) as usize, (full.3 / dd) as usize);
    let br = |v: &[u8]| v.chunks_exact(4).map(|c| c[1] as f64).sum::<f64>() / (v.len() / 4) as f64;
    println!(
        "잔결: 원본 {:.2} / 원래 크기 {:.2} / 빠른 {:.2} · 밝기: 원래 크기 {:.2} / 빠른 {:.2}",
        grain(&o, ww, hh),
        grain(&p, ww, hh),
        grain(&q, ww, hh),
        br(&p),
        br(&q)
    );
}

/// 남은 잔결: 점마다 이웃 4점 평균과의 차(밝기 G) 평균 — 화면에 보이는 자글자글함
fn grain(v: &[u8], ww: usize, hh: usize) -> f64 {
    let g = |x: usize, y: usize| v[(y * ww + x) * 4 + 1] as f64;
    let mut sum = 0.0;
    for y in 1..hh - 1 {
        for x in 1..ww - 1 {
            sum += (g(x, y) - (g(x - 1, y) + g(x + 1, y) + g(x, y - 1) + g(x, y + 1)) / 4.0).abs();
        }
    }
    sum / ((ww - 2) * (hh - 2)) as f64
}

/// 밝기 먼저 훑기: 깜빡임을 전체로 잰 값으로 → 근처로 잰 결과와 차이
fn whole_scan(s: &mut Session, base: &Settings, mid: usize) {
    let full = (0, 0, s.src.info().width as i32, s.src.info().height as i32);
    let near = s.region(Some(base), mid, full, 4, false, true, false).unwrap().0;
    let orig = s.region(None, mid, full, 4, false, true, false).unwrap().0;
    let g_near = s.fl.g.clone();
    let t0 = Instant::now();
    let sc = scan(&s.src, &|| false, &|_, _| {}).unwrap();
    println!(
        "밝기 먼저 훑기 {}장 {:.1}초, 장면 줄 그림 {}개 {}×{}",
        sc.t,
        t0.elapsed().as_secs_f64(),
        sc.thumb_ks.len(),
        sc.tw,
        sc.th
    );
    assert_eq!(sc.t, s.src.info().frames);
    assert_eq!(sc.thumbs.len(), sc.thumb_ks.len() * sc.th * sc.tw * 3);
    s.install_scan(sc, base).unwrap();
    assert!(s.flicker_json()["full"].as_bool().unwrap());
    let whole = timed("전체로 잰 결과 1/4", || s.region(Some(base), mid, full, 4, false, true, false).unwrap().0);
    let r = base.reach() as usize;
    let gd = (mid.saturating_sub(r)..=(mid + r).min(s.n - 1)).map(|k| (g_near[k] / s.fl.g[k]).ln().abs()).fold(0f64, f64::max);
    let big = near.iter().zip(&whole).map(|(x, y)| (*x as i32 - *y as i32).abs()).max().unwrap_or(0);
    println!(
        "근처로 잰 깜빡임 vs 전체: 곱 차 최대 {:.2}%, 결과 평균 차 {:.3}(가장 큰 차 {big}) / 지운 양 {:.2}",
        gd * 100.0,
        mad(&near, &whole),
        mad(&orig, &whole)
    );
}

#[test]
fn region_rect_inside_frame() {
    assert!(rect_fits((0, 0, 3840, 2160), 4, 3840, 2160));
    assert!(rect_fits((3836, 0, 8, 4), 8, 3840, 2160), "끝에서 줄임 한 칸 넘김은 받음");
    assert!(!rect_fits((0, 0, 2_000_000_000, 2_000_000_000), 1, 3840, 2160));
    assert!(!rect_fits((-4, 0, 8, 8), 1, 3840, 2160));
    assert!(!rect_fits((0, 0, 8, 8), 0, 3840, 2160));
    assert!(!rect_fits((0, 0, i32::MAX, 8), i32::MAX, 3840, 2160));
}

/// 준비 탭 하늘 본 고치기: 전부 땅으로 칠하면 결과 = 안 맞춤, 처음대로 = 처음 결과와 같은 바이트(기억한 결과를 버림)
#[test]
fn sky_edit_preview() {
    let Some(path) = sample(None) else { return };
    let path = &path;
    engine::set_threads(vn::render::cpu_count());
    let src = Source::open(path).unwrap();
    let base = settings_for(&src, &json!({})).unwrap();
    let none = settings_for(&src, &json!({"align": "none"})).unwrap();
    let mut s = Session::build(path, src, &base, 50, &|_, _, _| {}, &|| false).unwrap();
    let (w, h) = (s.src.info().width as i32, s.src.info().height as i32);
    let look = |s: &mut Session, st: &Settings| s.region(Some(st), 50, (0, 0, w, h), 4, false, false, false).unwrap().0;
    let first = look(&mut s, &base);
    s.sky_paint(&[[w as f64 / 2.0, h as f64 / 2.0, 1e5, 0.0]]).unwrap();
    assert!(s.sky_edit().is_some() && s.sky.as_ref().unwrap().iter().all(|&v| v == 0.0));
    let ground = look(&mut s, &base);
    assert_ne!(ground, first);
    assert_eq!(ground, look(&mut s, &none), "전부 땅 = 안 맞춤");
    s.sky_step(false).unwrap();
    assert!(s.sky_edit().is_none());
    assert_eq!(look(&mut s, &base), first, "되돌리기 = 칠하기 전");
    s.sky_step(true).unwrap();
    assert_eq!(look(&mut s, &base), ground, "다시 하기 = 칠한 뒤");
    assert_eq!(s.sky_hist()["undo"], 1);
    let (n, info) = (s.n, s.src.info().clone());
    let (auto, _) = vn::render::auto_sky_map_until(&s.src, 0, n, &|| false).unwrap();
    assert_eq!(auto.len(), info.height * info.width);
    s.set_sky(auto, false).unwrap();
    assert!(s.sky_edit().is_none());
    assert_eq!(look(&mut s, &base), first, "처음대로 = 처음 결과");
}

/// 열기 시간만(VN_TEST_OPEN = 원본): 근처 훑기·하늘 → 처음 빠른 미리보기(원본·결과). 전체를 안 훑어 긴 원본에도 바로 끝남
#[test]
fn open_time() {
    let Ok(path) = std::env::var("VN_TEST_OPEN") else {
        eprintln!("VN_TEST_OPEN 없음 → 건너뜀");
        return;
    };
    engine::set_threads(vn::render::cpu_count());
    engine::set_gpu(std::env::var("VN_TEST_GPU").as_deref() != Ok("0"));
    let t0 = Instant::now();
    let src = Source::open(&path).unwrap();
    let base = settings_for(&src, &json!({})).unwrap();
    let mid = src.info().frames / 2;
    println!("  살펴보기 {:.1}초", t0.elapsed().as_secs_f64());
    let (ph, pw, _) = picture(&src, mid, PIC_W).unwrap();
    println!("  가운데 장 그림 {pw}×{ph} {:.1}초", t0.elapsed().as_secs_f64());
    let say = |st: &str, d: usize, all: usize| {
        if st != "luma" || d == 0 || d == all {
            println!("  {st} {d}/{all} {:.1}초", t0.elapsed().as_secs_f64())
        }
    };
    let mut s = Session::build(&path, src, &base, mid, &say, &|| false).unwrap();
    let opened = t0.elapsed().as_secs_f64();
    let (w, h) = (s.src.info().width as i32, s.src.info().height as i32);
    let down = (w / 1024).max(1); // 화면 맞춤 언저리
    s.region(None, mid, (0, 0, w, h), down, false, false, false).unwrap();
    s.region(Some(&base), mid, (0, 0, w, h), down, false, false, false).unwrap();
    println!(
        "{}장 원본: 열기 {opened:.1}초(근처 {}장 훑음) → 처음 미리보기까지 {:.1}초",
        s.n,
        s.near.lumas.len(),
        t0.elapsed().as_secs_f64()
    );
    let t1 = Instant::now();
    let (th, tw, ks, rgb) = strip(&Source::open(&path).unwrap(), &|| false).unwrap();
    println!("  장면 줄 그림 {}장 {tw}×{th} {:.1}초", ks.len(), t1.elapsed().as_secs_f64());
    assert_eq!(ks.len(), STRIP.min(s.n));
    assert_eq!(rgb.len(), ks.len() * th * tw * 3);
    drop(s);
    stop_while_opening(&path, &base, mid);
}

/// 그만두기: 근처 3장째에서 멈추라 하면 바로 그만둠(하늘 지도는 하던 장을 마저 풂)
fn stop_while_opening(path: &str, base: &Settings, mid: usize) {
    let (t0, seen) = (Instant::now(), AtomicUsize::new(0));
    let src = Source::open(path).unwrap();
    let asked = Mutex::new(None);
    let r = Session::build(
        path,
        src,
        base,
        mid,
        &|st, d, _| {
            if st == "luma" {
                seen.store(d, Ordering::SeqCst)
            }
        },
        &|| seen.load(Ordering::SeqCst) >= 3 && *asked.lock().unwrap().get_or_insert_with(Instant::now) <= Instant::now(),
    );
    assert_eq!(r.err().as_deref(), Some("그만둠"));
    let at = asked.into_inner().unwrap().unwrap();
    println!("그만두기: 3장째({:.1}초)에 멈추라 함 → {:.1}초 뒤 끝남", (at - t0).as_secs_f64(), at.elapsed().as_secs_f64());
}
