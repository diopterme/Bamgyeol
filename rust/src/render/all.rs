//! 본 프로세스: 계획 → 분석 → 조각 프로세스들(runner.rs) → 이어 붙이기·비교 영상·별 궤적
use std::collections::BTreeMap;
use std::path::Path;

use serde_json::{json, Value};

use crate::disk;
use crate::engine::{self, Result, Settings};
use crate::lang::tr;
use crate::media::{self, MediaInfo};
use crate::photo;
use crate::progress::say;
use crate::source::Source;

use super::analyze::{camera_moved, AnalyzeFiles};
use super::child::analyze_step;
use super::plan::{chunk_on_gpu, cpu_count, plan_memory, plan_strips, MemPlan, PlanInput, FFMPEG_GB, GIVE_BACK_FROM};
use super::runner::Runner;
use super::{analysis_dir, io, preview_down, CHUNK, FEW_CORES, THREADS_ENV};

const MEM_FRACTION: f64 = 0.75; // 메모리 한도 기본 = 전체의 75%
const DISK_MIN_GB: f64 = 2.0; // 이보다 적게 남으면 멈춤(장을 반쯤 쓰다 끊기기 전에)
const DISK_HOLD_FRAMES: f64 = 8.0; // 큰 장은 16비트 그대로 이만큼 들어갈 자리를 남김
const HELD_BYTES: f64 = 6.0; // 16비트 RGB 한 화소

#[derive(Clone)]
pub struct AllOpts {
    pub trails: Option<Option<usize>>, // 별 궤적: None = 안 함, Some(None) = 전부, Some(Some(n)) = 최근 n장
    pub photo: Option<photo::Target>,  // 사진으로 저장(사진 묶음은 늘, 영상은 낱장 저장일 때)
    pub video: (Option<String>, Option<u32>), // 영상 저장 (형식, 비트)
    pub start: usize,
    pub count: usize,
    pub workers: Option<usize>,
    pub sky_frame: Option<usize>, // None = 처음 자동 칠
    pub mem_gb: Option<f64>,
    pub strip_from_mpix: f64,
    pub trails_gap: bool,      // 사진 별 궤적: 사진 사이 끊긴 점선 이어 주기
    pub analyze: AnalyzeFiles, // 앱이 준 분석 재료(밝기·하늘 본·하늘 움직임)와 훑은 밝기를 남길 자리
    pub compare: (bool, bool), // 비교용 SDR 영상 (원본 before, 결과 after)
}

/// 사용자가 정한 계산 스레드 수(THREADS_ENV). 값이 잘못됐으면 코어 수
pub fn user_threads() -> Option<usize> {
    std::env::var(THREADS_ENV).ok().map(|v| v.parse().unwrap_or_else(|_| cpu_count()))
}

/// 작업 기록(settings.json) 쓰기: 이미 다른 설정으로 만든 결과가 있으면 멈춤(이어하기는 같은 설정일 때만)
pub fn save_cfg(out: &str, cfg: &serde_json::Value) -> Result<()> {
    io(std::fs::create_dir_all(out), tr("출력 폴더를 못 만듦", "Could not create output folder"))?;
    let path = format!("{out}/settings.json");
    if Path::new(&path).is_file() {
        let old: serde_json::Value = serde_json::from_slice(&io(std::fs::read(&path), "settings.json")?)
            .map_err(|e| crate::t!("settings.json 형식 오류: {e}", "settings.json format error: {e}"))?;
        if old != *cfg {
            return Err(crate::t!(
                "{out} 에 다른 설정으로 만든 결과가 있습니다. 다른 폴더를 쓰세요.",
                "{out} already has a result made with different settings. Use another folder."
            ));
        }
    }
    io(std::fs::write(&path, serde_json::to_string_pretty(cfg).unwrap()), tr("settings.json 쓰기", "Writing settings.json"))
}

/// 조각 돌리기 전에 정한 것
pub(super) struct RunPlan {
    pub edges: Vec<usize>,         // 조각 경계(CHUNK 장마다, 끝 포함)
    pub todo: Vec<(usize, usize)>, // 아직 안 끝난 조각 [a, b)
    pub total: usize,              // 만들 장 수
    pub chunks: usize,             // 전체 조각 수
    pub pm: MemPlan,
    pub strip_pm: MemPlan,  // 통째로 돌리다 메모리가 모자라면 그 조각만 띠로 다시(이 계획)
    pub reserve: f64,       // 드라이브에 남겨 둘 GB
    pub free0: Option<f64>, // 시작 때 남은 GB
    pub give_back: bool,    // 맥: 놓은 메모리 바로 돌려주기
    pub threads: String,    // 조각 프로세스 계산 스레드 수
}

/// 완성본 만들기 → 끝 소식(ev = done) JSON(부른 쪽이 알림)
pub fn run_all(path: &str, src: &Source, out: &str, s: &Settings, o: &AllOpts, video_ext: &str) -> Result<Value> {
    let info = src.info();
    let mut plan = plan_run(path, src, out, s, o)?;
    say("", json!({"ev": "stage", "stage": "chunks"}));
    Runner::new(path, info, out, s, o, &mut plan).run()?;
    finish(path, src, out, s, o, &plan, video_ext)
}

/// 조각 나누기·메모리 계획·공간 확인·분석(아직 안 했으면) + 화면 알림
fn plan_run(path: &str, src: &Source, out: &str, s: &Settings, o: &AllOpts) -> Result<RunPlan> {
    let info = src.info();
    io(std::fs::create_dir_all(format!("{out}/chunks")), tr("출력 폴더", "Output folder"))?;
    let mut edges: Vec<usize> = (o.start..o.start + o.count).step_by(CHUNK).collect();
    edges.push(o.start + o.count);
    let total = edges[edges.len() - 1] - edges[0];
    let todo: Vec<(usize, usize)> = edges
        .windows(2)
        .map(|e| (e[0], e[1]))
        .filter(|(a, _)| !Path::new(&format!("{out}/chunks/{a:05}.done")).is_file())
        .collect();
    let chunks = edges.len() - 1;
    say(
        "",
        json!({"ev": "start", "frames": total, "chunks": chunks, "chunks_left": todo.len(), "source": info.kind,
                   "width": info.width, "height": info.height}),
    );
    let limit = o.mem_gb.unwrap_or(engine::total_memory_gb() * MEM_FRACTION)
        - if !src.is_video() && (o.video.0.is_some() || o.photo.is_none()) { FFMPEG_GB } else { 0.0 }; // 사진 묶음 + 영상·영상만: 영상 저장 ffmpeg 몫
    let pixels = (info.width * info.height) as f64;
    let (reserve, free0) = check_disk_start(out, pixels)?;
    let jxl_out = writes_jxl(src, s, o);
    let plan_in = PlanInput {
        pixels,
        settings: s,
        limit_gb: limit,
        chunks: todo.len().max(1),
        workers: default_workers(s, o),
        strip_from_mpix: o.strip_from_mpix,
        source: &info.kind,
        frames: o.count,
        gpu_gb: engine::gpu_memory_gb(),
        jxl_out,
        io_workers: crate::source::plan_io_workers(&info.kind),
    };
    let (pm, strip_pm) = (plan_memory(&plan_in), plan_strips(&plan_in));
    if !Path::new(&format!("{}/meta.json", analysis_dir(out))).is_file() {
        analyze_step(path, info, out, s, &o.analyze)?;
    }
    let give_back = cfg!(target_os = "macos") && pm.need_gb * pm.workers as f64 > GIVE_BACK_FROM * limit;
    say_plan(&pm, limit, give_back);
    say_device(s, &pm);
    let threads = user_threads().unwrap_or((cpu_count() / pm.workers).max(1)).to_string();
    Ok(RunPlan { edges, todo, total, chunks, pm, strip_pm, reserve, free0, give_back, threads })
}

/// 시작 때 남은 공간: 모자라면 이어가기도 여기서 바로 멈춤(훑기·조각 띄우기 전에) → (남길 GB, 처음 남은 GB)
fn check_disk_start(out: &str, pixels: f64) -> Result<(f64, Option<f64>)> {
    let reserve = (pixels * HELD_BYTES * DISK_HOLD_FRAMES / disk::GB).max(DISK_MIN_GB);
    let free0 = disk::free_gb(out);
    if let Some(f) = free0 {
        if f < reserve {
            return Err(disk::full_msg(out, Some(reserve)));
        }
        say("", json!({"ev": "disk", "disk_free_gb": f, "disk_need_gb": 0.0}));
    }
    Ok((reserve, free0))
}

/// 사진을 JXL 로 저장하나(형식을 못 정하면 그렇다고 — 메모리를 넉넉히, 영상만이면 아님)
fn writes_jxl(src: &Source, s: &Settings, o: &AllOpts) -> bool {
    !src.is_video()
        && o.photo.as_ref().is_some_and(|t| {
            photo::output_settings(src.info(), t, photo::Quality::from_settings(s)).map_or(true, |(os, _)| os.target == "jxl")
        })
}

/// 동시 조각 수(사용자가 안 정했을 때): GPU 판은 조각 하나가 이미 CPU 를 다 씀(동시 2개면 더 느림), 코어 적은 기계 CPU 판도 하나
fn default_workers(s: &Settings, o: &AllOpts) -> Option<usize> {
    if o.workers.is_some() {
        return o.workers;
    }
    let gpu_only = s.get("device") == "gpu" && engine::gpu_available();
    (gpu_only || (!chunk_on_gpu(s, false) && cpu_count() < FEW_CORES)).then_some(1)
}

fn say_plan(pm: &MemPlan, limit: f64, give_back: bool) {
    let (how, mode) = match (pm.strips, pm.compact, pm.hold) {
        (false, _, _) if pm.lean => (tr("통째(GPU 메모리 아껴)", "whole frame (saving GPU memory)"), "whole_lean"),
        (false, _, _) => (tr("통째", "whole frame"), "whole"),
        (true, false, true) => (tr("띠 처리(맞춘 이웃 들고)", "strips (keeping aligned neighbours)"), "strips_held"),
        (true, false, false) => (tr("띠 처리", "strips"), "strips"),
        (true, true, _) => (tr("띠 처리 + 16비트 보관", "strips + 16-bit storage"), "strips16"),
    };
    say(
        &crate::t!(
            "메모리: 한도 {limit:.1}GB, 조각 하나 약 {:.1}GB → {how}, 동시 {}개{}{}",
            "Memory: limit {limit:.1}GB, about {:.1}GB per chunk → {how}, {} at once{}{}",
            pm.need_gb,
            pm.workers,
            if give_back { tr(", 바로 돌려주기", ", free memory right away") } else { "" },
            if pm.over { tr(" (한도보다 큼: 느려질 수 있음)", " (over the limit: may be slow)") } else { "" }
        ),
        json!({"ev": "plan", "limit_gb": limit, "need_gb": pm.need_gb, "mode": mode, "workers": pm.workers, "over": pm.over, "give_back": give_back}),
    );
}

fn say_device(s: &Settings, pm: &MemPlan) {
    let dev = s.get("device");
    let dev_txt = match dev.as_str() {
        "gpu" => "GPU",
        "cpu" => "CPU",
        _ => tr("CPU+GPU(조각 하나만 GPU)", "CPU+GPU (one chunk on GPU)"),
    };
    let (used, why) = if dev != "cpu" && !engine::gpu_available() {
        ("cpu", tr("쓸 수 있는 GPU 가 없어 CPU", "no usable GPU, using CPU"))
    } else if dev == "both" && pm.workers < 2 {
        ("gpu", tr("동시 조각이 1개라 GPU 만", "one chunk at a time, GPU only"))
    } else {
        (dev.as_str(), "")
    };
    say(
        &crate::t!(
            "계산 장치: {dev_txt}{}",
            "Compute device: {dev_txt}{}",
            if why.is_empty() { String::new() } else { format!(" → {why}") }
        ),
        json!({"ev": "device", "asked": dev, "used": used, "reason": why}),
    );
}

/// 조각 이어 붙이기 → 완성본·(사진 묶음) 영상·비교용 SDR 영상, 별 궤적 → 끝 소식
fn finish(path: &str, src: &Source, out: &str, s: &Settings, o: &AllOpts, plan: &RunPlan, video_ext: &str) -> Result<Value> {
    say("", json!({"ev": "stage", "stage": "concat"}));
    let names: Vec<String> = plan.edges[..plan.edges.len() - 1].iter().map(|a| format!("{out}/chunks/{a:05}")).collect();
    let movs: Vec<String> = names.iter().map(|n| format!("{n}.mov")).collect();
    let p = Path::new(path.trim_end_matches(['/', '\\']));
    let stem =
        if src.is_video() { p.file_stem() } else { p.file_name() }.map_or("out".into(), |s| s.to_string_lossy().into_owned());
    let as_video = o.photo.is_none(); // 영상으로 저장(아니면 사진들 frames/)
    let final_path = if as_video {
        format!("{out}/{stem}_final{video_ext}")
    } else {
        crate::t!("{out}/frames/ ({}장)", "{out}/frames/ ({} frames)", o.count)
    };
    let photo_video =
        (!src.is_video() && o.photo.is_some() && o.video.0.is_some()).then(|| format!("{out}/{stem}_video{video_ext}"));
    if as_video {
        // 이어 붙인 완성본 = 조각들만큼 더 씀 → 모자라면 붙이기 전에
        let need =
            movs.iter().filter_map(|n| std::fs::metadata(n).ok()).map(|m| m.len() as f64).sum::<f64>() / disk::GB + plan.reserve;
        if disk::free_gb(out).is_some_and(|f| f < need) {
            return Err(disk::full_msg(out, Some(need)));
        }
        media::concat(&movs, &final_path)?;
    }
    if let Some(pv) = &photo_video {
        media::concat(&movs, pv)?;
    }
    let sdr = concat_compare(out, &stem, &names, o.compare)?;
    let output = if as_video { final_path.clone() } else { format!("{out}/frames") };
    let mut done = json!({"ev": "done", "output": output.clone(),
                          "after": sdr.get("after"), "before": sdr.get("before"), "video": photo_video});
    if let Some(tail) = o.trails {
        let made = make_trails(src, out, s, o, &stem, &final_path, tail)?;
        done["trails"] = made.video.into();
        done["trails_still"] = made.still.into();
        done["trails_sdr"] = made.preview.into();
    }
    Ok(done)
}

/// 비교용 SDR 영상 이어 붙이기(after·before 차례). 비교 영상 없이 만든 조각이 섞였으면(이어 하기) 건너뜀
fn concat_compare(
    out: &str,
    stem: &str,
    names: &[String],
    (before, after): (bool, bool),
) -> Result<BTreeMap<&'static str, String>> {
    let mut sdr = BTreeMap::new();
    for (kind, on) in [("after", after), ("before", before)] {
        if !on {
            continue;
        }
        let parts: Vec<String> = names.iter().map(|n| format!("{n}_{kind}.mp4")).collect();
        if parts.iter().all(|p| Path::new(p).is_file()) {
            let to = format!("{out}/{stem}_{kind}_sdr.mp4");
            media::concat(&parts, &to)?;
            sdr.insert(kind, to);
        }
    }
    Ok(sdr)
}

fn make_trails(
    src: &Source,
    out: &str,
    s: &Settings,
    o: &AllOpts,
    stem: &str,
    final_path: &str,
    tail: Option<usize>,
) -> Result<crate::trails::Made> {
    say(tr("별 궤적 쌓는 중…", "Building star trails…"), json!({"ev": "stage", "stage": "trails"}));
    let info: &MediaInfo = src.info();
    let made = match &o.photo {
        None => crate::trails::from_video(final_path, out, stem, o.video.0.as_deref(), o.video.1, tail, preview_down(info))?,
        Some(t) => {
            let (os, _) = photo::output_settings(info, t, photo::Quality::from_settings(s))?;
            let exif = match src {
                Source::Photos(ps) => Some(ps.files[o.start + o.count - 1].as_path()),
                Source::Video { .. } => None,
            };
            // 카메라가 움직이면 궤적이 땅·하늘 다 흘러 끊긴 데를 이을 뜻이 없음 → 잇지 않음
            let gap = o.trails_gap && !camera_moved(out)?;
            if o.trails_gap && !gap {
                say(
                    tr(
                        "카메라가 움직이는 사진 묶음이라 끊긴 궤적은 잇지 않음",
                        "The camera moves in this photo sequence, so broken trails are not joined",
                    ),
                    json!({"ev": "note", "text": tr("카메라가 움직여 끊긴 궤적은 잇지 않았습니다", "The camera moved, so broken trails were not joined")}),
                );
            }
            crate::trails::from_photos(&format!("{out}/frames"), out, stem, &os, info, exif, gap)?
        }
    };
    say(
        &crate::t!("별 궤적: {}", "Star trails: {}", made.video.as_deref().unwrap_or(&made.still)),
        json!({"ev": "note", "text": tr("별 궤적을 만들었습니다", "Star trails created")}),
    );
    Ok(made)
}
