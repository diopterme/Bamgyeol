//! vn-render: 완성본 만들기 (lab/render_video.py 를 Rust 로).
//! vn-render all <영상 파일|사진 폴더> <출력 폴더> [옵션] — 옵션은 vn-render all --help.
//! vn-render schema = 화면용 설정 표 JSON. analyze·chunk 는 all 이 스스로 부르는 단계(숨김).
//! --progress json 규약(stdout 한 줄 JSON, 입력 "stop" = 멈춤 코드 3)은 src/progress.rs.
use std::path::Path;

use clap::{ArgAction, Args, Parser, Subcommand};
use serde_json::{json, Value};

use vn::engine::{self, Result, Settings};
use vn::lang::tr;
use vn::media::{self, VideoPick};
use vn::photo;
use vn::progress::{self, say};
use vn::render::{self, AllOpts, AnalyzeFiles, ChunkRun};
use vn::source::{self, Source};

#[derive(Parser, Debug)]
#[command(name = "vn-render", about = "노이즈 제거 완성본 만들기")]
struct Cli {
    #[command(subcommand)]
    cmd: Cmd,
}

#[derive(Subcommand, Debug)]
#[allow(clippy::large_enum_variant)] // 프로세스마다 한 번 만드는 값
enum Cmd {
    /// 화면용 설정 표 JSON
    Schema,
    /// 완성본 만들기(분석 → 조각 여럿 → 이어 붙이기, 끝난 조각은 건너뜀)
    All(AllArgs),
    /// 작게 훑어 깜빡임 곱·하늘 지도 → <출력>/analysis/
    #[command(hide = true)]
    Analyze(AnalyzeArgs),
    /// 조각 [a, b) 짝 여럿을 차례로
    #[command(hide = true)]
    Chunk(ChunkArgs),
}

/// 별 궤적 꼬리: 전부 쌓기 / 최근 N장
#[derive(Clone, Copy, Debug, PartialEq)]
enum Trails {
    All,
    Last(usize),
}

const MAX_TRAIL_FRAMES: usize = 10000;

fn parse_trails(v: &str) -> std::result::Result<Trails, String> {
    if v == "all" {
        return Ok(Trails::All);
    }
    v.parse::<usize>()
        .ok()
        .filter(|n| (1..=MAX_TRAIL_FRAMES).contains(n))
        .map(Trails::Last)
        .ok_or(vn::t!("--trails 는 all 또는 장 수(1 이상)입니다: {v}", "--trails is all or a frame count (1 or more): {v}"))
}

/// 0 또는 1
fn parse_bit(v: &str) -> std::result::Result<bool, String> {
    match v {
        "0" => Ok(false),
        "1" => Ok(true),
        _ => Err(vn::t!("값은 0 또는 1 입니다: {v}", "Value must be 0 or 1: {v}")),
    }
}

/// 조각 비교 영상 "원본 결과" 두 자리(11·10·01·00)
fn parse_compare(v: &str) -> std::result::Result<(bool, bool), String> {
    match v.as_bytes() {
        [a, b] if b"01".contains(a) && b"01".contains(b) => Ok((*a == b'1', *b == b'1')),
        _ => Err(vn::t!("--compare 는 두 자리 0·1 입니다: {v}", "--compare takes two digits, each 0 or 1: {v}")),
    }
}

#[derive(Args, Debug)]
struct AllArgs {
    /// 영상 파일 또는 사진 폴더(JXL·TIFF·PNG·JPG·HEIC·AVIF·RAW 낱장 — 결과는 <출력>/frames/ 에 원본 이름으로, RAW 는 16비트 TIFF)
    src: String,
    /// 출력 폴더(작업 기록·조각·결과)
    out: String,
    /// 설정 JSON(바꾼 값만)
    #[arg(long, default_value = "{}")]
    settings: String,
    /// 동시 조각 수(없으면 메모리 계획대로)
    #[arg(long)]
    workers: Option<usize>,
    /// 메모리 한도 GB(없으면 전체의 75%)
    #[arg(long)]
    mem_gb: Option<f64>,
    /// 이 백만 화소 이상이면 메모리가 남아도 띠 먼저
    #[arg(long, default_value_t = render::STRIP_FIRST_MPIX)]
    strip_from: f64,
    /// 시작 장
    #[arg(long, default_value_t = 0)]
    start: usize,
    /// 장 수(없으면 끝까지)
    #[arg(long)]
    count: Option<usize>,
    /// 하늘 지도 기준 장(없으면 처음 자동 칠 = 세 지점 비교)
    #[arg(long)]
    sky_frame: Option<usize>,
    /// 사진 저장 형식 jxl|tiff|png|jpg|heic|avif. 영상에 주면 낱장 사진(<출력>/frames/<영상 이름>_000001.<형식> …)
    #[arg(long)]
    format: Option<String>,
    /// json = 화면용 기계 줄(stdout), 입력 "stop" 줄이나 입력 닫힘 = 멈춤(코드 3, 다시 부르면 이어함)
    #[arg(long, value_parser = ["json"])]
    progress: Option<String>,
    /// 영상 저장 prores|hevc|h264. 사진 묶음에 주면 결과를 영상(<stem>_video, 30장/초)으로도
    #[arg(long)]
    video: Option<String>,
    /// 영상 비트 8|10
    #[arg(long)]
    video_bits: Option<u32>,
    /// 별 궤적: all = 전부 쌓기, N = 최근 N장 꼬리(영상은 궤적 영상 + 한 장 TIFF, 사진은 한 장)
    #[arg(long, value_parser = parse_trails)]
    trails: Option<Trails>,
    /// 손으로 잰 노이즈 기록 JSON(앱 준비 탭)을 영상 전체에 고정(없으면 8장마다 자동으로 잼)
    #[arg(long)]
    noise: Option<String>,
    /// 사진 저장 색 bt709|p3|bt2020(없으면 원본 따라)
    #[arg(long)]
    photo_color: Option<String>,
    /// 사진 저장 밝기 sdr|pq|hlg(없으면 원본 따라)
    #[arg(long)]
    photo_tone: Option<String>,
    /// 사진 저장 비트 8|10|16(없으면 형식 기본)
    #[arg(long)]
    photo_bits: Option<u32>,
    /// 사진 묶음 별 궤적에서 사진 사이 끊긴 점선 잇기(1 = 이어 줌, 움직인 별만)
    #[arg(long, value_parser = parse_bit, action = ArgAction::Set, default_value = "1")]
    trails_gap: bool,
    /// 앱이 원본 전체를 훑어 둔 작은 밝기 .npy(장 수·높이·폭) — 있으면 분석이 다시 훑지 않음(장 수가 다르면 훑음)
    #[arg(long)]
    lumas: Option<String>,
    /// 앱 준비 탭에서 손으로 고친 하늘 본 .npy(가만있는 카메라, 격자 크기) — 있으면 하늘 지도를 안 찾음
    #[arg(long)]
    sky: Option<String>,
    /// 앱 준비 탭에서 잰 하늘 움직임 .json(설정 sky_hold 일 때) — 있으면 분석이 안 잼
    #[arg(long)]
    sky_motion: Option<String>,
    /// 앱이 찾은 제자리 물체 .npy(원래 크기 0/1, 미리보기와 같은 것) — 있으면 분석이 안 찾음
    #[arg(long)]
    steady: Option<String>,
    /// 0 = 비교용 SDR 영상(before·after)을 안 만듦(앱 완성 작업)
    #[arg(long, value_parser = parse_bit, action = ArgAction::Set, default_value = "1")]
    compare: bool,
    /// 1 = 사진 묶음을 사진 없이 영상만(<stem>_final, 형식은 --video, 없으면 ProRes)
    #[arg(long, value_parser = parse_bit, action = ArgAction::Set, default_value = "0")]
    video_only: bool,
    /// 영상 저장 색 bt709|p3|bt2020(없으면 원본 따라)
    #[arg(long)]
    video_color: Option<String>,
    /// 영상 저장 밝기 sdr|pq|hlg(없으면 원본 따라)
    #[arg(long)]
    video_tone: Option<String>,
    /// 영상 프로파일 proxy|lt|422|hq|4444 / main|main10|main422-10|main444-10 / high
    #[arg(long)]
    video_profile: Option<String>,
    /// HEVC·H.264 화질 0~51
    #[arg(long)]
    video_crf: Option<u32>,
}

impl AllArgs {
    fn photo_target(&self) -> photo::Target {
        photo::Target {
            format: self.format.clone(),
            primaries: self.photo_color.clone(),
            transfer: self.photo_tone.clone(),
            bits: self.photo_bits,
        }
    }

    /// 렌더 선택(count = 원본 길이에 맞춘 장 수)
    fn all_opts(&self, as_photos: bool, count: usize) -> AllOpts {
        AllOpts {
            trails: self.trails.map(|t| match t {
                Trails::All => None,
                Trails::Last(n) => Some(n),
            }),
            photo: as_photos.then(|| self.photo_target()),
            video: (self.video.clone(), self.video_bits),
            start: self.start,
            count,
            workers: self.workers,
            sky_frame: self.sky_frame,
            mem_gb: self.mem_gb,
            strip_from_mpix: self.strip_from,
            analyze: AnalyzeFiles {
                lumas: self.lumas.clone(),
                lumas_out: std::env::var(render::LUMAS_OUT_ENV).ok(),
                sky: self.sky.clone(),
                sky_motion: self.sky_motion.clone(),
                steady: self.steady.clone(),
            },
            compare: (self.compare, self.compare),
            trails_gap: self.trails_gap,
        }
    }

    fn video_pick(&self) -> VideoPick<'_> {
        VideoPick {
            target: self.video.as_deref(),
            bits: self.video_bits,
            color: self.video_color.as_deref(),
            tone: self.video_tone.as_deref(),
            profile: self.video_profile.as_deref(),
            crf: self.video_crf,
        }
    }
}

/// analyze·chunk 공통: 본 프로세스가 넘기는 것
#[derive(Args, Debug)]
struct StepArgs {
    src: String,
    out: String,
    /// 본 프로세스가 연 원본 정보(media::info_arg)
    #[arg(long)]
    info: Option<String>,
    /// 이 프로세스 계산에 GPU 를 쓸지(없으면 엔진 기본)
    #[arg(long, value_parser = parse_bit)]
    gpu: Option<bool>,
    /// 계산 스레드 수(없으면 코어 수)
    #[arg(long)]
    threads: Option<usize>,
    /// 입력이 닫히면 끝냄(본 프로세스가 끝나거나 죽으면 같이)
    #[arg(long)]
    watch_stdin: bool,
    /// 장마다·훑기 1% 마다 기계용 줄을 stdout 에
    #[arg(long)]
    progress_lines: bool,
}

#[derive(Args, Debug)]
struct AnalyzeArgs {
    #[command(flatten)]
    step: StepArgs,
    #[arg(long)]
    lumas: Option<String>,
    #[arg(long)]
    lumas_out: Option<String>,
    #[arg(long)]
    sky: Option<String>,
    #[arg(long)]
    sky_motion: Option<String>,
    #[arg(long)]
    steady: Option<String>,
}

#[derive(Args, Debug)]
struct ChunkArgs {
    #[command(flatten)]
    step: StepArgs,
    /// <시작 장> <끝 장> 짝 여러 개
    #[arg(required = true)]
    ranges: Vec<usize>,
    #[arg(long, value_parser = parse_compare, default_value = "11")]
    compare: (bool, bool),
    /// 띠 높이(0 = 통째, -1 = 엔진 자동)
    #[arg(long, default_value_t = -1, allow_negative_numbers = true)]
    strip_rows: i32,
    #[arg(long)]
    compact: bool,
    #[arg(long)]
    strip_hold: bool,
    #[arg(long)]
    gpu_lean: bool,
}

fn read_json(path: &str, what: &str) -> Result<Value> {
    let text = std::fs::read(path).map_err(|e| vn::t!("{what}을 못 읽음 {path}: {e}", "Could not read {what} {path}: {e}"))?;
    serde_json::from_slice(&text).map_err(|e| vn::t!("{what} 형식 오류: {e}", "{what} format error: {e}"))
}

fn load_cfg(out: &str) -> Result<Value> {
    let text = std::fs::read(format!("{out}/settings.json"))
        .map_err(|e| vn::t!("{out}/settings.json 을 못 읽음: {e}", "Could not read {out}/settings.json: {e}"))?;
    serde_json::from_slice(&text).map_err(|e| vn::t!("settings.json 형식 오류: {e}", "settings.json format error: {e}"))
}

fn note(n: &str) {
    say(&vn::t!("알림: {n}", "Note: {n}"), json!({"ev": "note", "text": n}));
}

/// 저장 옵션 조합 검사. as_photos = 사진으로 저장(사진 묶음은 영상만이 아니면, 영상은 --format 이 있을 때 낱장)
fn check_save_options(a: &AllArgs, source: &Source, as_photos: bool) -> Result<()> {
    let target = a.photo_target();
    if a.video_only && (source.is_video() || a.format.is_some() || target != photo::Target::default()) {
        return Err(tr(
            "--video-only 는 사진 묶음에서 --format·--photo-* 없이 씁니다",
            "--video-only is for photo sequences, without --format or --photo-*",
        )
        .into());
    }
    if source.is_video() && a.format.is_none() && target != photo::Target::default() {
        return Err(tr(
            "--photo-* 는 사진으로 저장할 때(사진 묶음, 또는 영상에 --format)만 씁니다",
            "--photo-* is only for saving as photos (a photo sequence, or a video with --format)",
        )
        .into());
    }
    if source.is_video() && a.format.is_some() && a.video.is_some() {
        return Err(tr(
            "영상을 낱장 사진으로 저장할 때는 --video 를 같이 쓸 수 없습니다",
            "--video cannot be used when saving a video as individual photos",
        )
        .into());
    }
    if as_photos && a.video.is_none() && a.video_bits.is_some() {
        return Err(tr("--video-bits 는 --video 와 같이 씁니다", "--video-bits needs --video").into());
    }
    let pick = a.video_pick();
    if as_photos
        && a.video.is_none()
        && (pick.color.is_some() || pick.tone.is_some() || pick.profile.is_some() || pick.crf.is_some())
    {
        return Err(tr(
            "--video-color·--video-tone·--video-profile·--video-crf 는 영상으로 저장할 때만 씁니다",
            "--video-color, --video-tone, --video-profile and --video-crf are only for saving as video",
        )
        .into());
    }
    Ok(())
}

/// 영상으로 저장하면 그 고르기를 작업 기록에 → 결과 확장자
fn record_video(cfg: &mut Value, a: &AllArgs, info: &media::MediaInfo) -> Result<&'static str> {
    let pick = a.video_pick();
    let (vo, notes) = media::video_output_to(info, &pick)?; // 안 되는 조합이면 여기서 멈춤
    notes.iter().for_each(|n| note(n));
    if a.video.is_some() || a.video_bits.is_some() {
        cfg["video"] = vo.target.clone().into();
        cfg["video_bits"] = vo.bits.into();
    }
    if let Some(c) = pick.color {
        cfg["video_color"] = c.into();
    }
    if let Some(t) = pick.tone {
        cfg["video_tone"] = t.into();
    }
    if pick.profile.is_some() {
        cfg["video_profile"] = vo.profile.clone().into(); // HDR 이라 올린 것까지(조각이 비트와 안 어긋나게)
    }
    if let Some(c) = pick.crf {
        cfg["video_crf"] = c.into();
    }
    Ok(vo.ext())
}

/// 사진으로 저장하면 그 고르기를 작업 기록에(고른 것만 — 고르기 없이 만든 작업 폴더와 이어하기 기록이 같게)
fn record_photo(cfg: &mut Value, a: &AllArgs, info: &media::MediaInfo, s: &Settings) -> Result<()> {
    let target = a.photo_target();
    let (_, notes) = photo::output_settings(info, &target, photo::Quality::from_settings(s))?; // 안 되는 형식이면 여기서 멈춤
    notes.iter().for_each(|n| note(n));
    cfg["format"] = a.format.clone().into();
    for (k, v) in [("photo_color", &target.primaries), ("photo_tone", &target.transfer)] {
        if let Some(v) = v {
            cfg[k] = v.clone().into();
        }
    }
    if let Some(b) = target.bits {
        cfg["photo_bits"] = b.into();
    }
    Ok(())
}

/// 손으로 잰 노이즈 기록 → 작업 폴더에 둘 모양(읽기·검사)
fn read_noise(path: &str) -> Result<Value> {
    let v = read_json(path, tr("노이즈 기록", "noise profile"))?;
    let flat = engine::profiles_from_json(&v)?;
    Ok(engine::profiles_to_json(&flat, v["meta"].clone()))
}

/// 작업 폴더 noise.json 에 둠(이미 다른 기록으로 만든 결과가 있으면 멈춤)
fn store_noise(n: &Value, out: &str) -> Result<()> {
    let np = format!("{out}/noise.json");
    if Path::new(&np).is_file()
        && std::fs::read(&np).ok().and_then(|b| serde_json::from_slice::<Value>(&b).ok()).as_ref() != Some(n)
    {
        return Err(vn::t!(
            "{out} 에 다른 노이즈 기록으로 만든 결과가 있습니다. 다른 폴더를 쓰세요.",
            "{out} already has a result made with a different noise profile. Use another folder."
        ));
    }
    std::fs::write(&np, serde_json::to_string_pretty(&n).map_err(|e| e.to_string())?).map_err(|e| e.to_string())
}

fn run_all_cmd(a: &AllArgs) -> Result<()> {
    let source = Source::open(&a.src)?;
    let info = source.info();
    engine::set_threads(render::user_threads().unwrap_or_else(render::cpu_count));
    stay_awake();
    let settings: Value = serde_json::from_str(&a.settings)
        .map_err(|e| vn::t!("--settings 는 JSON 이어야 합니다: {e}", "--settings must be JSON: {e}"))?;
    let as_photos = (!source.is_video() && !a.video_only) || a.format.is_some();
    check_save_options(a, &source, as_photos)?;
    let settings = source::with_source_defaults(&source, &settings);
    let n = info.frames;
    if a.start >= n {
        return Err(vn::t!(
            "시작 장({})이 영상 길이({n}장)를 넘습니다",
            "Start frame ({}) is past the end of the video ({n} frames)",
            a.start
        ));
    }
    let count = a.count.unwrap_or(n - a.start).min(n - a.start);
    let s = Settings::from_json(&settings)?;
    let mut cfg = json!({"settings": settings, "start": a.start, "count": count, "sky_frame": a.sky_frame});
    if a.video_only {
        cfg["video_only"] = true.into();
    }
    // 영상 = 저장 형식, 사진 묶음 = --video 가 있으면 영상도 같이 저장
    let video_ext = if !as_photos || a.video.is_some() { record_video(&mut cfg, a, info)? } else { ".mov" };
    if as_photos {
        record_photo(&mut cfg, a, info, &s)?;
    }
    let noise = a.noise.as_deref().map(read_noise).transpose()?;
    if noise.is_some() {
        cfg["noise"] = true.into();
    }
    std::fs::create_dir_all(&a.out).map_err(|e| vn::t!("출력 폴더를 못 만듦: {e}", "Could not create output folder: {e}"))?;
    if let Some(n) = &noise {
        store_noise(n, &a.out)?;
    }
    let o = a.all_opts(as_photos, count);
    let done = if s.flag("flicker_again") {
        vn::again::run(&a.src, &source, &a.out, &settings, &cfg, &o, video_ext)?
    } else {
        render::save_cfg(&a.out, &cfg)?;
        render::run_all(&a.src, &source, &a.out, &s, &o, video_ext)?
    };
    say(&vn::t!("완성: {}", "Done: {}", done["output"].as_str().unwrap_or("")), done);
    Ok(())
}

/// analyze·chunk 시작: 원본 열기·작업 기록 읽기 → (원본, 작업 기록, 설정)
fn open_step(st: &StepArgs) -> Result<(Source, Value, Settings)> {
    if let Some(on) = st.gpu {
        engine::set_gpu(on);
    }
    progress::set_lines(st.progress_lines);
    let known = st.info.as_deref().and_then(|j| media::info_from_arg(&st.src, j));
    let mut source = Source::open_known(&st.src, known)?;
    engine::set_threads(st.threads.unwrap_or_else(render::cpu_count));
    if st.watch_stdin {
        progress::exit_when_stdin_closes();
    }
    let cfg = load_cfg(&st.out)?;
    vn::again::apply_source(&mut source, &cfg); // 깜빡임 한 번 더 잡기 2단계: 원본 형식·최대 밝기
    let s = Settings::from_json(&cfg["settings"])?;
    Ok((source, cfg, s))
}

fn cfg_usize(cfg: &Value, k: &str) -> Result<usize> {
    cfg[k].as_u64().map(|v| v as usize).ok_or(vn::t!("settings.json 에 {k} 가 없습니다", "settings.json has no {k}"))
}

fn run_analyze(a: &AnalyzeArgs) -> Result<()> {
    let (source, cfg, s) = open_step(&a.step)?;
    let files = AnalyzeFiles {
        lumas: a.lumas.clone(),
        lumas_out: a.lumas_out.clone(),
        sky: a.sky.clone(),
        sky_motion: a.sky_motion.clone(),
        steady: a.steady.clone(),
    };
    render::analyze(
        &source,
        &a.step.out,
        &s,
        cfg_usize(&cfg, "start")?,
        cfg_usize(&cfg, "count")?,
        cfg["sky_frame"].as_u64().map(|v| v as usize),
        &files,
    )
}

fn run_chunks(c: &ChunkArgs) -> Result<()> {
    if !c.ranges.len().is_multiple_of(2) {
        return Err(tr("chunk 는 <시작 장> <끝 장> 짝이 필요합니다", "chunk needs <start frame> <end frame> pairs").into());
    }
    let (source, cfg, s) = open_step(&c.step)?;
    let out = c.step.out.as_str();
    let noise = if cfg["noise"].as_bool() == Some(true) {
        Some(engine::profiles_from_json(&read_json(&format!("{out}/noise.json"), "noise.json")?)?)
    } else {
        None
    };
    let target = photo::Target {
        format: cfg["format"].as_str().map(String::from),
        primaries: cfg["photo_color"].as_str().map(String::from),
        transfer: cfg["photo_tone"].as_str().map(String::from),
        bits: cfg["photo_bits"].as_u64().map(|b| b as u32),
    };
    // 사진으로 저장: 사진 묶음은 영상만이 아니면, 영상은 format 이 있을 때(낱장)
    let as_photos = (!source.is_video() && cfg["video_only"].as_bool() != Some(true)) || target.format.is_some();
    let pick = VideoPick::from_cfg(&cfg);
    let run = ChunkRun {
        start: cfg_usize(&cfg, "start")?,
        count: cfg_usize(&cfg, "count")?,
        photo: as_photos.then_some(&target),
        video: &pick,
        noise: noise.as_deref(),
        strip_rows: c.strip_rows,
        compact: c.compact,
        hold: c.strip_hold,
        lean: c.gpu_lean,
        compare: c.compare,
    };
    for (i, ab) in c.ranges.chunks(2).enumerate() {
        render::chunk(&source, out, &s, &run, ab[0], ab[1])?;
        println!("{}", json!({"ev": "chunk_end", "chunk": ab[0], "next": c.ranges.get(2 * i + 2)}));
    }
    Ok(())
}

/// 렌더가 도는 동안 컴퓨터가 잠들지 않게(화면은 꺼져도 됨). 이 프로세스가 끝나면 저절로 풀림.
/// 윈도우는 사람이 안 만지면 계산 중이어도 잠듦.
fn stay_awake() {
    #[cfg(windows)]
    {
        #[link(name = "kernel32")]
        extern "system" {
            fn SetThreadExecutionState(flags: u32) -> u32;
        }
        const ES_CONTINUOUS: u32 = 0x8000_0000;
        const ES_SYSTEM_REQUIRED: u32 = 0x0000_0001;
        // 이 스레드(본 스레드)가 살아 있는 동안 유지 — all 은 끝날 때까지 본 스레드에서 조각을 기다림
        if unsafe { SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED) } == 0 {
            eprintln!(
                "{}",
                tr(
                    "알림: 잠들기 막기를 못 켰습니다(윈도우 절전 설정대로 잠들 수 있음)",
                    "Note: could not keep the computer awake (it may sleep per the Windows power settings)"
                )
            );
        }
    }
    #[cfg(target_os = "macos")]
    {
        // -i = 쉬는 동안 잠들기 막음, -w = 이 프로세스가 끝나면 같이 끝남
        let r = std::process::Command::new("/usr/bin/caffeinate")
            .args(["-i", "-w", &std::process::id().to_string()])
            .stdin(std::process::Stdio::null())
            .stdout(std::process::Stdio::null())
            .stderr(std::process::Stdio::null())
            .spawn();
        if let Err(e) = r {
            eprintln!("{}", vn::t!("알림: 잠들기 막기를 못 켰습니다({e})", "Note: could not keep the computer awake ({e})"));
        }
    }
}

/// 일꾼 스레드가 panic 으로 죽어도 부모가 기록 끝 "오류:" 줄로 까닭을 보게(기본 글 뒤에 한 줄 더)
fn report_panics() {
    let default = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        default(info);
        let p = info.payload();
        let msg = p.downcast_ref::<&str>().copied().or_else(|| p.downcast_ref::<String>().map(String::as_str)).unwrap_or("");
        let at = info.location().map(|l| format!(" ({}:{})", l.file(), l.line())).unwrap_or_default();
        eprintln!("오류: {}", vn::t!("예기치 못한 오류 — {msg}{at}", "Unexpected error: {msg}{at}"));
    }));
}

/// clap 오류 → 한 줄 문구(기계용 줄·"오류:" 줄에 그대로)
fn parse_error_text(e: &clap::Error) -> String {
    let text = e.render().to_string();
    let body: Vec<&str> =
        text.lines().take_while(|l| !l.starts_with("Usage:")).map(str::trim).filter(|l| !l.is_empty()).collect();
    body.join(" ").trim_start_matches("error:").trim().to_string()
}

fn run(cli: Cli) -> Result<()> {
    match cli.cmd {
        Cmd::Schema => {
            println!("{}", engine::settings_schema());
            Ok(())
        }
        Cmd::All(a) => run_all_cmd(&a),
        Cmd::Analyze(a) => run_analyze(&a),
        Cmd::Chunk(c) => run_chunks(&c),
    }
}

fn fail(e: &str) -> ! {
    say("", json!({"ev": "error", "text": e}));
    eprintln!("오류: {e}");
    std::process::exit(1);
}

fn main() {
    vn::lang::ko(); // 언어를 VN_LANG 에 적어 둠(C++ 코어가 읽음)
    report_panics();
    progress::keep_std_handles_private();
    // LibRaw(brew 판)는 OpenMP 로 스레드를 띄움 → 사진 여러 장을 같이 풀 때·엔진 계산과 서로 CPU 를 빼앗음.
    // 파이썬 rawpy 의 LibRaw 도 한 스레드. 사용자가 정했으면 그대로.
    if std::env::var_os("OMP_NUM_THREADS").is_none() {
        std::env::set_var("OMP_NUM_THREADS", "1");
    }
    let args: Vec<String> = std::env::args().collect();
    // 옵션 검사보다 먼저: 화면이 부른 거면 오류도 기계용 줄로
    if let Some(i) = args.iter().position(|a| a == "--progress") {
        if args.get(i + 1).map(String::as_str) == Some("json") {
            progress::set_json(true);
            progress::stop_on_stdin();
        }
    }
    let cli = match Cli::try_parse_from(&args) {
        Ok(c) => c,
        Err(e) if !e.use_stderr() => {
            let _ = e.print(); // --help
            return;
        }
        Err(e) => fail(&parse_error_text(&e)),
    };
    if let Err(e) = engine::check_abi().and_then(|_| run(cli)) {
        fail(&e);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parse(args: &[&str]) -> std::result::Result<Cli, String> {
        Cli::try_parse_from(std::iter::once("vn-render").chain(args.iter().copied())).map_err(|e| parse_error_text(&e))
    }

    fn all(args: &[&str]) -> AllArgs {
        match parse(&[&["all", "src", "out"], args].concat()).unwrap().cmd {
            Cmd::All(a) => a,
            other => panic!("{other:?}"),
        }
    }

    /// 앱(jobs.rs)·lab/golden.py 가 쓰는 옵션 모양이 그대로 읽힘
    #[test]
    fn all_flags_as_app_sends() {
        let a = all(&[
            "--settings",
            "{\"stack\":\"reject\"}",
            "--progress",
            "json",
            "--compare",
            "0",
            "--format",
            "tiff",
            "--video",
            "hevc",
            "--video-bits",
            "10",
            "--lumas",
            "l.npy",
            "--sky",
            "s.npy",
            "--sky-motion",
            "m.json",
            "--noise",
            "n.json",
            "--trails",
            "30",
            "--trails-gap",
            "0",
            "--photo-color",
            "p3",
            "--photo-tone",
            "sdr",
            "--photo-bits",
            "8",
            "--video-color",
            "bt709",
            "--video-tone",
            "sdr",
            "--video-profile",
            "main10",
            "--video-crf",
            "20",
            "--mem-gb",
            "5.0",
            "--workers",
            "2",
            "--strip-from",
            "0.3",
            "--start",
            "3",
            "--count",
            "20",
            "--sky-frame",
            "7",
        ]);
        assert_eq!(a.settings, "{\"stack\":\"reject\"}");
        assert!(!a.compare && !a.trails_gap && !a.video_only);
        assert_eq!(a.trails, Some(Trails::Last(30)));
        assert_eq!((a.start, a.count, a.sky_frame, a.workers), (3, Some(20), Some(7), Some(2)));
        assert_eq!((a.mem_gb, a.strip_from), (Some(5.0), 0.3));
        assert_eq!((a.photo_bits, a.video_bits, a.video_crf), (Some(8), Some(10), Some(20)));
    }

    #[test]
    fn all_defaults() {
        let a = all(&[]);
        assert_eq!(a.settings, "{}");
        assert!(a.compare && a.trails_gap && !a.video_only);
        assert_eq!((a.start, a.count, a.trails, a.progress), (0, None, None, None));
        assert_eq!(a.strip_from, render::STRIP_FIRST_MPIX);
        assert_eq!(all(&["--trails", "all", "--video-only", "1"]).trails, Some(Trails::All));
    }

    #[test]
    fn bad_options_are_errors() {
        let bad = |a: &[&str]| parse(&[&["all", "src", "out"], a].concat()).is_err();
        assert!(bad(&["--count", "3", "--count", "4"]), "같은 옵션 두 번");
        assert!(bad(&["--nope", "1"]), "모르는 옵션");
        assert!(bad(&["--progress", "text"]));
        assert!(bad(&["--trails", "0"]));
        assert!(bad(&["--compare", "2"]));
        assert!(bad(&["--video-only", "yes"]));
        assert!(bad(&["--start", "x"]));
        assert!(parse(&["all", "src"]).is_err(), "출력 폴더 없음");
    }

    /// 본 프로세스가 조각·분석에 넘기는 인자 모양(render.rs step_cmd·run_all)
    #[test]
    fn step_args_as_parent_sends() {
        let c = match parse(&[
            "chunk",
            "src",
            "out",
            "--info",
            "{}",
            "--gpu",
            "1",
            "0",
            "48",
            "48",
            "96",
            "--compare",
            "10",
            "--threads",
            "4",
            "--strip-rows",
            "1024",
            "--compact",
            "--strip-hold",
            "--gpu-lean",
            "--progress-lines",
            "--watch-stdin",
        ])
        .unwrap()
        .cmd
        {
            Cmd::Chunk(c) => c,
            other => panic!("{other:?}"),
        };
        assert_eq!(c.ranges, [0, 48, 48, 96]);
        assert_eq!((c.compare, c.strip_rows, c.step.threads, c.step.gpu), ((true, false), 1024, Some(4), Some(true)));
        assert!(c.compact && c.strip_hold && c.gpu_lean && c.step.progress_lines && c.step.watch_stdin);
        let d = match parse(&["chunk", "src", "out", "0", "48"]).unwrap().cmd {
            Cmd::Chunk(c) => c,
            other => panic!("{other:?}"),
        };
        assert_eq!((d.compare, d.strip_rows, d.step.gpu), ((true, true), -1, None));
        let a = match parse(&["analyze", "src", "out", "--lumas-out", "o.npy", "--sky", "s.npy", "--watch-stdin"]).unwrap().cmd {
            Cmd::Analyze(a) => a,
            other => panic!("{other:?}"),
        };
        assert_eq!((a.lumas_out.as_deref(), a.sky.as_deref(), a.lumas), (Some("o.npy"), Some("s.npy"), None));
        assert!(parse(&["chunk", "src", "out"]).is_err(), "조각 범위 없음");
    }
}
