//! 분석 단계: 작게 훑어 깜빡임 곱·하늘 지도·하늘 움직임 → <out>/analysis/
use std::sync::atomic::{AtomicUsize, Ordering};
use std::time::Instant;

use crate::engine::{self, Image, Result, Settings};
use crate::media::MediaInfo;
use crate::npy;
use crate::progress::{self};
use crate::source::Source;
use serde_json::json;

use super::sky::{auto_sky_map_until, sky_edit_step, sky_grow, sky_map};
use super::{analysis_dir, io};

const MIN_SIZE: (usize, usize) = (128, 72); // 이보다 작은 장은 분석 전에 막음

/// 앱이 훑어 둔 밝기 파일([장 수, 높이, 폭]) 중 [start, start+count) — 원본 장 수와 다르거나 못 읽으면 None(다시 훑음)
fn cached_lumas(path: &str, frames: usize, start: usize, count: usize) -> Option<(Vec<f32>, usize, usize, usize)> {
    // 구간만 읽음(긴 원본의 밝기 파일은 크고, 짧은 시험이면 그 구간만 필요)
    let (shape, v) =
        npy::read_rows::<f32>(path, start, count).map_err(|e| println!("analyze: 훑어 둔 밝기를 못 씀({e}) → 다시 훑음")).ok()?;
    if shape.len() != 3 || shape[0] != frames {
        println!("analyze: 훑어 둔 밝기 장 수가 원본과 다름({shape:?}, 원본 {frames}장) → 다시 훑음");
        return None;
    }
    Some((v, count, shape[1], shape[2]))
}

/// 렌더가 원본 전체를 훑었으면 그 밝기를 앱이 준 자리에(다음 작업이 다시 안 훑게). 구간 작업은 안 남김. 실패해도 렌더는 계속
#[allow(clippy::too_many_arguments)]
fn save_scanned(path: &str, lumas: &[f32], t: usize, sh: usize, sw: usize, start: usize, count: usize, frames: usize) {
    if start != 0 || count != frames || t != frames {
        return;
    }
    let tmp = format!("{path}.part");
    let r = npy::write(&tmp, &[t, sh, sw], lumas).and_then(|_| io(std::fs::rename(&tmp, path), "밝기 이름 바꾸기"));
    if let Err(e) = r {
        println!("analyze: 훑은 밝기를 남기지 못함(계속함): {e}");
    }
}

/// 분석이 받는 앱 쪽 파일(있으면 그 일을 건너뜀)과 남길 자리
#[derive(Clone, Default, Debug, PartialEq)]
pub struct AnalyzeFiles {
    pub lumas: Option<String>,      // 앱이 원본 전체를 훑어 둔 작은 밝기(.npy)
    pub lumas_out: Option<String>,  // 원본 전체를 훑었으면 밝기를 여기에
    pub sky: Option<String>,        // 손으로 고친 하늘 본(격자 .npy)
    pub sky_motion: Option<String>, // 잰 하늘 움직임(.json, 설정 sky_hold 일 때)
}

/// sky_frame = None 이면 처음 자동 칠(auto_sky_map_until)
/// 아주 작은 장은 깜빡임 칸·노이즈 재기가 엉뚱한 문구("숫자가 아님")로 멈춤 → 먼저 분명하게
fn check_size(info: &crate::media::MediaInfo) -> Result<()> {
    if info.width < MIN_SIZE.0 || info.height < MIN_SIZE.1 {
        return Err(format!(
            "장이 너무 작습니다({}×{}): 가로 {}·세로 {} 이상이어야 합니다",
            info.width, info.height, MIN_SIZE.0, MIN_SIZE.1
        ));
    }
    Ok(())
}

pub fn analyze(
    src: &Source,
    out: &str,
    s: &Settings,
    start: usize,
    count: usize,
    sky_frame: Option<usize>,
    files: &AnalyzeFiles,
) -> Result<()> {
    let t0 = Instant::now();
    let info = src.info();
    check_size(info)?;
    let scan_all = s.flag("flicker");
    let (lumas, t, sh, sw) = scan_lumas(src, scan_all, start, count, files, t0)?;
    if t == 0 {
        return Err("원본에서 장을 하나도 못 읽었습니다".into());
    }
    let (g, cells) = if scan_all {
        let gc = engine::flicker_analysis(&lumas, t, sh, sw, s)?;
        if let Some(p) = &files.lumas_out {
            save_scanned(p, &lumas, t, sh, sw, start, count, info.frames);
        }
        gc
    } else {
        let (gy, gx) = engine::flicker_grid(sh, sw, s)?;
        (vec![1.0; t], vec![1.0; t * gy * gx])
    };
    let (gy, gx) = engine::flicker_grid(sh, sw, s)?;
    let dir = analysis_dir(out);
    io(std::fs::create_dir_all(&dir), "분석 폴더")?;
    npy::write(&format!("{dir}/g.npy"), &[t], &g)?;
    npy::write(&format!("{dir}/cells.npy"), &[t, gy, gx], &cells)?;
    let moves = if s.get("align") == "sky" { write_sky(src, &dir, s, start, t, sky_frame, files)? } else { false };
    let meta = serde_json::json!({"frames": t, "moves": moves});
    io(std::fs::write(format!("{dir}/meta.json"), meta.to_string()), "분석 기록")?;
    println!(
        "analyze: {t}장 {:.0}초{}",
        t0.elapsed().as_secs_f64(),
        if moves {
            " (카메라 움직임: 별 정렬은 가만있는 카메라용 — 움직임 정렬을 쓰세요)"
        } else {
            ""
        }
    );
    Ok(())
}

/// 작은 밝기 [장 수 t, 높이, 폭] → (밝기, t, 높이, 폭). 앱이 훑어 둔 것이 있으면 그것.
/// 깜빡임을 끄면(scan_all 아님) 곱은 다 1(엔진이 밝기를 안 봄) → 전 장 훑기 대신 첫 장 하나로 칸 크기만
fn scan_lumas(
    src: &Source,
    scan_all: bool,
    start: usize,
    count: usize,
    files: &AnalyzeFiles,
    t0: Instant,
) -> Result<(Vec<f32>, usize, usize, usize)> {
    let info = src.info();
    let cached = if scan_all { files.lumas.as_deref().and_then(|p| cached_lumas(p, info.frames, start, count)) } else { None };
    if cached.is_some() {
        println!("analyze: 앱이 훑어 둔 밝기 씀");
    }
    Ok(match cached {
        Some(c) => c,
        None if !scan_all => {
            let (l, _, sh, sw) = src.small_lumas(start, 1, &|_| Ok(()))?;
            println!("analyze: 깜빡임 끔 — 훑기 건너뜀");
            (l, count, sh, sw)
        }
        None => {
            // 1% 마다 몇 장째인지 기계용 줄로(본 프로세스가 작업 줄로 넘김)
            let (on, last) = (progress::lines(), AtomicUsize::new(usize::MAX));
            src.small_lumas(start, count, &|done| {
                let pct = done * 100 / count.max(1);
                if on && last.swap(pct, Ordering::Relaxed) != pct {
                    let eta = t0.elapsed().as_secs_f64() / done as f64 * (count - done) as f64;
                    println!("{}", json!({"ev": "scan", "done": done, "total": count, "eta_sec": eta}));
                }
                Ok(())
            })?
        }
    })
}

/// 하늘 지도(+ 설정 sky_hold 면 하늘 움직임) → 분석 폴더. 카메라가 움직이는 영상인가를 돌려줌
fn write_sky(
    src: &Source,
    dir: &str,
    s: &Settings,
    start: usize,
    t: usize,
    sky_frame: Option<usize>,
    files: &AnalyzeFiles,
) -> Result<bool> {
    let info = src.info();
    let (sky, moves) = match files.sky.as_deref().and_then(|p| user_sky(p, info)) {
        Some(v) => (v, false), // ponytail: 고친 본이면 카메라 움직임을 안 잼(궤적 잇기만 씀, 화면에서 꺼 둠)
        None => match sky_frame {
            Some(f) => sky_map(src, start, t, f)?,
            None => auto_sky_map_until(src, start, t, &|| false)?,
        },
    };
    // 파이썬 판과 같게 반정밀도로 보관(조각은 이것을 다시 실수로 씀)
    let half: Vec<half::f16> = sky.iter().map(|&v| half::f16::from_f32(v)).collect();
    npy::write(&format!("{dir}/sky.npy"), &[info.height, info.width], &half)?;
    if s.flag("sky_hold") {
        let sky: Vec<f32> = half.iter().map(|v| v.to_f32()).collect();
        hold_sky_motion(src, dir, start, t, sky_frame, &sky, files.sky_motion.as_deref())?;
    }
    Ok(moves)
}

/// 하늘 움직임 한 번 재서 고정(sky_hold): 앱이 잰 값(--sky-motion)이 있으면 그것, 없으면 하늘 지도 기준 장 근처에서 잼
/// (기준 장 → 3/4 → 1/4 → 1/2 지점 차례로, 처음 잰 것). 다 못 재면 적지 않음 = 조각이 장마다 맞추기로
fn hold_sky_motion(
    src: &Source,
    dir: &str,
    start: usize,
    t: usize,
    sky_frame: Option<usize>,
    sky: &[f32],
    measured: Option<&str>,
) -> Result<()> {
    let path = format!("{dir}/{SKY_MOTION_FILE}");
    if let Some(p) = measured {
        let v = read_sky_motion(p)?;
        io(std::fs::write(&path, json!({"v": v}).to_string()), "하늘 움직임 기록")?;
        println!("analyze: 앱에서 잰 하늘 움직임 씀");
        return Ok(());
    }
    let n = src.info().frames;
    let picks = sky_frame.into_iter().chain([n * 3 / 4, n / 4, n / 2]);
    for r in picks.map(|p| p.clamp(start, start + t - 1)) {
        let (lo, hi) = (r.saturating_sub(HOLD_REACH).max(start), (r + HOLD_REACH + 1).min(start + t));
        if hi - lo < 2 {
            continue;
        }
        let frames: Vec<Image> = src
            .images(lo, hi - lo, &|_| true)?
            .into_iter()
            .map(|f| f.ok_or_else(|| "장을 못 읽음".to_string()))
            .collect::<Result<_>>()?;
        if let Some(v) = engine::measure_sky(&frames, r - lo, sky)? {
            io(std::fs::write(&path, json!({"v": v}).to_string()), "하늘 움직임 기록")?;
            println!("analyze: 하늘 움직임 {r}번 장에서 잼(영상 내내 이 값)");
            return Ok(());
        }
    }
    println!("analyze: 하늘 움직임을 못 잼(별이 보이는 장이 없음) → 장마다 맞추기");
    Ok(())
}

pub(super) const SKY_MOTION_FILE: &str = "sky_motion.json";
const HOLD_REACH: usize = 3; // 하늘 움직임 재기: 기준 장 앞뒤 이만큼(멀리 잰 값일수록 정확, 기본 창 ±3 과 같게)

/// 하늘 움직임 파일({"v": [숫자 SKY_MOTION_LEN 개]})
pub fn read_sky_motion(path: &str) -> Result<Vec<f64>> {
    let j: serde_json::Value = serde_json::from_slice(&io(std::fs::read(path), "하늘 움직임 파일")?)
        .map_err(|e| format!("하늘 움직임 파일 형식 오류: {e}"))?;
    let v: Vec<f64> = j["v"].as_array().ok_or("하늘 움직임 파일에 v 가 없습니다")?.iter().filter_map(|x| x.as_f64()).collect();
    if v.len() != engine::SKY_MOTION_LEN {
        return Err("하늘 움직임 파일 크기가 다릅니다".into());
    }
    Ok(v)
}

/// 분석에서 카메라가 움직이는 원본으로 봤나(meta.json moves, 옛 판이 만든 분석 폴더는 follow)
pub(super) fn camera_moved(out: &str) -> Result<bool> {
    let dir = analysis_dir(out);
    let meta: serde_json::Value = serde_json::from_slice(&io(std::fs::read(format!("{dir}/meta.json")), "분석 기록")?)
        .map_err(|e| format!("분석 기록을 못 읽음: {e}"))?;
    Ok(meta["moves"].as_bool().or(meta["follow"].as_bool()).unwrap_or(false))
}

/// 앱에서 손으로 고친 하늘 본(all --sky, 격자 크기 .npy) → 원래 크기. 없거나 크기가 다르면 None(분석이 찾음)
fn user_sky(path: &str, info: &MediaInfo) -> Option<Vec<f32>> {
    let (shape, v) = npy::read::<half::f16>(path).map_err(|e| println!("analyze: 고친 하늘 본을 못 씀({e}) → 다시 찾음")).ok()?;
    let k = sky_edit_step(info.width);
    if shape != [info.height / k, info.width / k] {
        println!("analyze: 고친 하늘 본 크기가 원본과 다름({shape:?}) → 다시 찾음");
        return None;
    }
    println!("analyze: 앱에서 고친 하늘 본 씀");
    let small: Vec<f32> = v.iter().map(|x| x.to_f32()).collect();
    Some(sky_grow(&small, shape[0], shape[1], info.height, info.width))
}
