//! 조각 단계: [a, b) 장을 처리해 영상 조각·사진으로 저장(+ 비교용 SDR 미리보기)
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{sync_channel, Receiver, SyncSender};
use std::sync::Mutex;
use std::time::{Duration, Instant};

use crate::as_le_bytes;
use crate::engine::{self, CodeScale, Image, OutSpec, Output, Renderer, RendererSetup, Result, Settings};
use crate::lang::tr;
use crate::media::{self, Pipe, VideoOut};
use crate::npy;
use crate::photo::{self, OutSettings};
use crate::prof;
use crate::progress::{self};
use crate::source::{IoKind, Source};
use serde_json::json;

use super::analyze::{read_sky_motion, SKY_MOTION_FILE, STEADY_FILE};
use super::{analysis_dir, io, preview_down};

const OUT_BITS: i32 = 10; // 영상 저장: ProRes 422 HQ 10비트
const THUMB_EVERY: Duration = Duration::from_secs(2); // 화면용 "최근 완성 장" 그림을 이만큼마다

/// 결과 받는 곳: 영상 조각 파일 또는 사진 저장 일꾼들
enum Sink {
    Video(Pipe, VideoOut),
    Photos(SyncSender<PhotoJob>),
}

/// 사진 한 장 쓰기 일(저장 스레드가 차례 맞춰 미리보기까지 넘긴 뒤 일꾼에게)
struct PhotoJob {
    rgb: Vec<f32>,
    h: usize,
    w: usize,
    k: usize,
    seed: u64,
}

/// 사진 저장 일꾼들이 같이 보는 설정
struct PhotoOut {
    folder: String,
    stems: Vec<String>,         // 장마다 저장 이름(확장자 빼고)
    exif: Option<Vec<PathBuf>>, // 촬영 정보를 옮겨 올 원본(영상에서 뽑은 장은 없음)
    out: OutSettings,
    src: (String, String),
    peak: Option<u32>,
    dither: f64,
    lumas: Option<String>, // 깜빡임 한 번 더 잡기 1단계: 저장하는 장의 작은 밝기를 여기에(2단계가 다시 안 훑게)
}

impl PhotoOut {
    fn save(&self, j: PhotoJob) -> Result<()> {
        let stem = &self.stems[j.k];
        let ext = photo::out_ext(&self.out.target);
        let (path, part) = (format!("{}/{stem}{ext}", self.folder), format!("{}/{stem}.part{ext}", self.folder));
        prof::time("저장: 사진 파일 쓰기", || {
            photo::write_image(
                Path::new(&part),
                &j.rgb,
                j.h,
                j.w,
                &self.out,
                (&self.src.0, &self.src.1),
                self.peak,
                self.exif.as_ref().map(|f| f[j.k].as_path()),
                self.dither,
                j.seed,
            )
        })?;
        if let Some(dir) = &self.lumas {
            // 2단계가 이 사진을 열어 재는 것과 같은 계산(저장된 값과 차이는 1/65535 이하)
            let matrix = photo::matrix_of(&self.out.primaries);
            let small = Image::from_rgb(&j.rgb, j.h, j.w, photo::SMALL_WIDTH, matrix)?;
            let (h, w) = small.dims();
            let mut v = vec![0f32; h * w];
            small.luma_small(&self.out.transfer, matrix, &mut v)?;
            let (p, done) = (format!("{dir}/{:06}.part.npy", j.k), format!("{dir}/{:06}.npy", j.k));
            npy::write(&p, &[h, w], &v)?;
            io(std::fs::rename(&p, &done), tr("밝기 이름 바꾸기", "Renaming brightness file"))?;
        }
        // 다 쓴 것만 진짜 이름 → 멈췄을 때 반쯤 쓴 사진이 남지 않음
        io(std::fs::rename(&part, &path), tr("사진 이름 바꾸기", "Renaming photo"))
    }
}

/// 사진 저장 일꾼: 끝난 장(순서 무관)을 받아 파일로. 실패해도 남은 장은 받아 버림(안 받으면 넘기는 쪽이 영원히 기다림)
fn saver_loop(rx: &Mutex<Receiver<PhotoJob>>, po: &PhotoOut) -> Result<()> {
    engine::set_serial_here(true); // 본 계산의 일꾼을 빼앗지 않게
    let mut failed = None;
    loop {
        let job = prof::time("저장: 사진 일꾼 기다림", || rx.lock().unwrap().recv());
        match job {
            // 일꾼이 panic 으로 죽으면 넘기는 쪽이 영원히 기다림 → 오류로 바꿔 받음
            Ok(j) if failed.is_none() => {
                failed = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| po.save(j)))
                    .unwrap_or_else(|_| Err(tr("사진 저장 중 예기치 못한 오류", "Unexpected error while saving photo").into()))
                    .err()
            }
            Ok(_) => {}
            Err(_) => return failed.map_or(Ok(()), Err),
        }
    }
}

struct Writer {
    sink: Sink,
    photo_video: Option<(Pipe, VideoOut)>, // 사진 묶음일 때 영상도 저장(--video)
    src: (String, String),                 // 원본 (밝기 방식, 색 범위)
    after: Option<Pipe>,                   // 비교용 SDR 영상(완성 작업엔 없음)
    before: Option<Pipe>,
    matrix: String,
    dither: f64,
    down: usize,
    pv: (usize, usize), // 미리보기 (폭, 높이)
    progress: Option<Progress>,
}

/// 화면용(--progress json): 끝난 장마다 한 줄, THUMB_EVERY 마다 그 장 미리보기를 JPG 로("최근 완성 장")
struct Progress {
    a: usize,
    thumb: String,
    last: Option<Instant>,
}

impl Progress {
    /// 이번 장 그림을 남길 때인가(미리보기를 그때만 만들려고)
    fn due(&self) -> bool {
        self.last.is_none_or(|t| t.elapsed() >= THUMB_EVERY)
    }

    fn frame(&mut self, k: usize, rgb: Option<&[u8]>, (w, h): (usize, usize)) {
        let mut ev = json!({"ev": "frame", "chunk": self.a, "frame": k});
        if let Some(rgb) = rgb.filter(|r| !r.is_empty() && self.due()) {
            match save_thumb(&self.thumb, rgb, w, h) {
                Ok(()) => {
                    ev["thumb"] = self.thumb.clone().into();
                    self.last = Some(Instant::now());
                }
                Err(e) => eprintln!(
                    "{}",
                    crate::t!(
                        "최근 완성 장 그림 저장 실패(계속함): {e}",
                        "Could not save the latest frame thumbnail (continuing): {e}"
                    )
                ),
            }
        }
        println!("{ev}");
    }
}

/// 결과 미리보기 한 장 → 비교 영상·화면 그림
fn after_frame(
    after: &mut Option<Pipe>,
    progress: &mut Option<Progress>,
    pv: (usize, usize),
    k: usize,
    sdr: Option<&[u8]>,
) -> Result<()> {
    if let (Some(p), Some(v)) = (after, sdr) {
        prof::time("저장: 미리보기 넘기기", || p.write(v))?;
    }
    if let Some(p) = progress {
        p.frame(k, sdr, pv);
    }
    Ok(())
}

/// 다 쓴 뒤 이름을 바꿈 → 화면이 반쯤 쓴 그림을 읽지 않음
fn save_thumb(path: &str, rgb: &[u8], w: usize, h: usize) -> Result<()> {
    let part = format!("{path}.part");
    jpeg_encoder::Encoder::new_file(&part, 85)
        .and_then(|e| e.encode(rgb, w as u16, h as u16, jpeg_encoder::ColorType::Rgb))
        .map_err(|e| format!("JPG: {e}"))?;
    io(std::fs::rename(&part, path), tr("그림 이름 바꾸기", "Renaming image"))
}

impl Writer {
    /// 이번 장 결과 미리보기가 필요한가(비교 영상 또는 화면 "최근 완성 장")
    fn want_sdr(&self) -> bool {
        self.after.is_some() || self.progress.as_ref().is_some_and(Progress::due)
    }

    /// 한 장 저장 + 미리보기(render_video.emit / photo_seq.PhotoWriter)
    fn emit(&mut self, mut o: Output, small_in: &[u8], seed: u64) -> Result<()> {
        let k = o.frame() as usize;
        let want = self.want_sdr();
        match &mut self.sink {
            Sink::Video(pipe, vo) if vo.convert => {
                let rgb = prof::time("저장: RGB 만들기", || o.rgb(&self.matrix))?;
                let codes = converted_codes(rgb, &self.src, vo, self.dither, seed)?;
                prof::time("저장: 영상에 넘기기", || pipe.write(as_le_bytes(&codes)))?;
                let sdr = sdr_if(want, &o, &self.matrix, self.down)?;
                after_frame(&mut self.after, &mut self.progress, self.pv, k, sdr.as_deref())?;
            }
            Sink::Video(pipe, _) => {
                // 미리보기가 필요 없으면 줄임 0 = 코드값만(엔진이 마무리에서 이미 만들었으면 그대로)
                let down = if want { self.down as i32 } else { 0 };
                prof::time("저장: 코드값·미리보기 만들기", || {
                    o.encode(&OutSpec { bits: OUT_BITS, dither: self.dither, seed, matrix: &self.matrix, down })
                })?;
                prof::time("저장: 영상에 넘기기", || pipe.write(as_le_bytes(o.codes().unwrap())))?;
                let pv = o.preview().map(<[u8]>::to_vec);
                after_frame(&mut self.after, &mut self.progress, self.pv, k, pv.as_deref())?;
            }
            Sink::Photos(saver) => {
                let (h, w) = o.dims()?;
                let rgb = prof::time("저장: RGB 만들기", || o.rgb(&self.matrix))?;
                let sdr = sdr_if(want, &o, &self.matrix, self.down)?;
                after_frame(&mut self.after, &mut self.progress, self.pv, k, sdr.as_deref())?;
                if let Some((pipe, vo)) = &mut self.photo_video {
                    if vo.convert {
                        let codes = converted_codes(rgb.clone(), &self.src, vo, self.dither, seed)?;
                        prof::time("저장: 영상에 넘기기", || pipe.write(as_le_bytes(&codes)))?;
                    } else {
                        // 평면 → 10비트 코드값(평면은 여기서 놓임 — RGB·미리보기는 위에서 이미 만듦)
                        o.encode(&OutSpec { bits: OUT_BITS, dither: self.dither, seed, matrix: &self.matrix, down: 0 })?;
                        prof::time("저장: 영상에 넘기기", || pipe.write(as_le_bytes(o.codes().unwrap())))?;
                    }
                }
                drop(o);
                prof::time("저장: 사진 일꾼에 넘기기 기다림", || saver.send(PhotoJob { rgb, h, w, k, seed }))
                    .map_err(|_| tr("사진 저장 일꾼이 멈췄습니다", "Photo saving worker stopped").to_string())?;
            }
        }
        match &mut self.before {
            Some(p) => prof::time("저장: 원본 미리보기 넘기기", || p.write(small_in)),
            None => Ok(()),
        }
    }

    fn close(self) -> Result<()> {
        if let Sink::Video(p, _) = self.sink {
            p.close()?;
        }
        if let Some((p, _)) = self.photo_video {
            p.close()?;
        }
        if let Some(p) = self.after {
            p.close()?;
        }
        self.before.map_or(Ok(()), Pipe::close)
    }
}

/// 저장 쪽 밝기 방식·색으로 바꾼 16비트 RGB 코드값(H.264 + HDR 원본 등) — 사진 저장과 같은 바꾸기
fn converted_codes(mut rgb: Vec<f32>, src: &(String, String), vo: &VideoOut, dither: f64, seed: u64) -> Result<Vec<u16>> {
    engine::convert_rgb(&mut rgb, (&src.0, &src.1), (&vo.transfer, &vo.primaries), 1000.0)?;
    engine::quantize_rgb(&rgb, 16, dither, seed)
}

/// 저장 스레드: 한 장씩(앞 장 저장이 끝나야 다음 장을 받음)
fn writer_loop(rx: Receiver<(Output, Vec<u8>, u64)>, mut wr: Writer) -> Result<()> {
    engine::set_serial_here(true); // 본 계산의 일꾼을 빼앗지 않게
    while let Ok((o, small_in, seed)) = prof::time("저장: 다음 장 기다림", || rx.recv()) {
        wr.emit(o, &small_in, seed)?;
    }
    prof::time("저장: 닫기(인코더 끝)", || wr.close())
}

/// 조각 프로세스가 받는 것: 작업 구간·저장 고르기 + 본 프로세스가 메모리 계획으로 정한 처리 방식
pub struct ChunkRun<'a> {
    pub start: usize, // 작업 구간 [start, start+count)
    pub count: usize,
    pub photo: Option<&'a photo::Target>, // 사진으로 저장(사진 묶음은 늘, 영상은 낱장 저장일 때)
    pub video: &'a media::VideoPick<'a>,  // 영상 저장 고르기
    pub noise: Option<&'a [f64]>,         // 손으로 잰 노이즈 기록(평평한 배열)
    pub strip_rows: i32,                  // 띠 높이(0 = 통째, -1 = 엔진 자동: 큰 장만 띠)
    pub compact: bool,                    // 영상 원본 장을 16비트 코드값으로 보관
    pub hold: bool,                       // 띠일 때 맞춘 이웃을 통째로 들고 씀
    pub lean: bool,                       // 큰 장 통째 + GPU 메모리 아껴 쓰기
    pub compare: (bool, bool),            // 비교용 SDR 영상 (원본 before, 결과 after)
}

/// 조각 안 차례: 만들 장 [a, b), 읽을 원본 [lo, hi), 창(가운데 장 뒤 half 장, 앞 after 장)
#[derive(Clone, Copy)]
struct Span {
    a: usize,
    b: usize,
    lo: usize,
    hi: usize,
    half: usize,
    after: usize,
}

/// 장마다 결과를 어떻게 받을지
struct Finish<'a> {
    compare: (bool, bool),
    down: usize,
    dither: f64,
    matrix: &'a str,
    engine_out: bool, // 엔진이 저장 코드값·미리보기까지 만듦(마무리에서)
}

/// 조각 [a, b) 를 처리해 저장
pub fn chunk(src: &Source, out: &str, s: &Settings, run: &ChunkRun, a: usize, b: usize) -> Result<()> {
    let t0 = Instant::now();
    let info = src.info();
    let (half, after) = (s.reach() as usize, s.ahead() as usize);
    let span = Span { a, b, lo: run.start.max(a.saturating_sub(half)), hi: (run.start + run.count).min(b + after), half, after };
    let renderer = open_renderer(src, out, s, run)?;
    let tag = format!("{out}/chunks/{a:05}");
    let dither = if s.flag("deband") { 1.0 } else { 0.0 };
    let (jtx, jrx) = sync_channel::<PhotoJob>(0);
    let (sink, photo_out) = open_sink(src, out, s, run, &tag, dither, jtx)?;
    let converting = matches!(&sink, Sink::Video(_, vo) if vo.convert);
    let writer = open_writer(src, run, &tag, sink, dither, a)?;
    // 엔진이 저장 코드값·미리보기까지 GPU 에서 만들 수 있으면(CUDA, 영상만) 마무리에서, 아니면 저장 스레드가 평면에서
    // ponytail: 사진 묶음 영상만은 저장 스레드에서(GPU 마무리는 영상 원본에서만 확인함)
    let engine_out = photo_out.is_none() && src.is_video() && !converting && engine::gpu_encode_supported();
    let fin = Finish { compare: run.compare, down: writer.down, dither, matrix: &info.matrix, engine_out };
    let stamps = run_frames(src, &renderer, span, &fin, writer, photo_out, jrx, t0)?;
    let mut done = serde_json::json!({"frames": b - a, "sec_per_frame": t0.elapsed().as_secs_f64() / (b - a) as f64});
    if stamps.len() > 8 {
        // 앞 5장(데우기) 뺀 장당 시간
        let n = stamps.len();
        done["stable_sec_per_frame"] = ((stamps[n - 1] - stamps[4]).as_secs_f64() / (n - 5) as f64).into();
    }
    prof::report(&format!("chunk {a}"));
    io(std::fs::write(format!("{tag}.done"), done.to_string()), tr("조각 기록", "Chunk record"))
}

/// 분석 결과(깜빡임 곱·하늘 지도·하늘 움직임)와 손으로 잰 노이즈로 창 처리기를 만듦
fn open_renderer(src: &Source, out: &str, s: &Settings, run: &ChunkRun) -> Result<Renderer> {
    let info = src.info();
    let dir = analysis_dir(out);
    let (_, g) = npy::read::<f64>(&format!("{dir}/g.npy"))?;
    let (cshape, cells) = npy::read::<f64>(&format!("{dir}/cells.npy"))?;
    // 하늘 지도는 영상 내내 하나: 카메라가 움직여도 따라 옮기지 않음(움직이는 카메라는 움직임 정렬)
    let sky: Option<Vec<f32>> = if s.get("align") != "sky" {
        None
    } else {
        let (_, h) = npy::read::<half::f16>(&format!("{dir}/sky.npy"))?;
        Some(h.iter().map(|v| v.to_f32()).collect())
    };
    let cs: CodeScale = media::code_scale(info.bits, info.full_range);
    let compact = src.is_video() && run.compact;
    let mut renderer = Renderer::new(&RendererSetup {
        settings: s,
        transfer: &info.transfer,
        matrix: &info.matrix,
        start: run.start as i32,
        g: &g,
        cells: Some((&cells, cshape[1..].iter().product())),
        sky: sky.as_deref().map(|v| (v, info.height, info.width)),
        sky_key: None,
        strip_rows: run.strip_rows,
        hold_aligned: run.hold,
        gpu_lean: run.lean,
        compact: compact.then_some(cs),
    })?;
    if let Some(n) = run.noise {
        renderer.fix_profiles(n)?; // 손으로 잰 노이즈 기록: 영상 전체에 이 값
    }
    let steady = format!("{dir}/{STEADY_FILE}");
    if s.get("align") == "sky" && Path::new(&steady).exists() {
        let (shape, m) = npy::read::<u8>(&steady)?;
        if shape != [info.height, info.width] {
            return Err(tr("제자리 물체 지도 크기가 원본과 다릅니다", "Steady mask size differs from the source").into());
        }
        renderer.steady(&m, info.height, info.width)?;
    }
    let held = format!("{dir}/{SKY_MOTION_FILE}");
    if s.get("align") == "sky" && s.flag("sky_hold") && Path::new(&held).exists() {
        renderer.hold_sky(&read_sky_motion(&held)?)?;
    }
    Ok(renderer)
}

/// 결과 받는 곳: 영상 조각 파일, 또는 사진 저장 일꾼들(jtx 로 넘김) + 그 일꾼들이 같이 보는 설정
fn open_sink(
    src: &Source,
    out: &str,
    s: &Settings,
    run: &ChunkRun,
    tag: &str,
    dither: f64,
    jtx: SyncSender<PhotoJob>,
) -> Result<(Sink, Option<PhotoOut>)> {
    let info = src.info();
    let Some(t) = run.photo else {
        // 영상, 또는 사진 묶음 영상만
        let (vo, _) = media::video_output_to(info, run.video)?;
        return Ok((Sink::Video(media::video_writer(&format!("{tag}.mov"), info, &vo)?, vo), None));
    };
    let folder = format!("{out}/frames");
    io(std::fs::create_dir_all(&folder), tr("사진 폴더", "Photo folder"))?;
    let (o, _) = photo::output_settings(info, t, photo::Quality::from_settings(s))?;
    let stems = src.stems();
    let exif = match src {
        Source::Photos(ps) => Some(ps.files.clone()),
        Source::Video { .. } => None,
    };
    let src = (info.transfer.clone(), info.primaries.clone());
    // 1단계 표시 = again 이 만든 폴더. 색을 바꿔 저장하면 재는 값이 저장된 것과 달라 안 잼
    let lumas =
        Some(format!("{out}/lumas")).filter(|d| Path::new(d).is_dir() && src == (o.transfer.clone(), o.primaries.clone()));
    Ok((Sink::Photos(jtx), Some(PhotoOut { folder, stems, exif, out: o, src, peak: info.peak, dither, lumas })))
}

/// 저장 스레드: 결과 받는 곳 + (사진 묶음) 영상 + 비교용 SDR 영상 + 화면용 진행
fn open_writer(src: &Source, run: &ChunkRun, tag: &str, sink: Sink, dither: f64, a: usize) -> Result<Writer> {
    let info = src.info();
    let photo_video = match (src, run.video.target) {
        (Source::Photos(_), Some(_)) if run.photo.is_some() => {
            let (vo, _) = media::video_output_to(info, run.video)?;
            Some((media::video_writer(&format!("{tag}.mov"), info, &vo)?, vo))
        }
        _ => None,
    };
    let down = preview_down(info);
    let (pw, ph) = (info.width / down, info.height / down);
    let preview = |kind: &str| media::preview_writer(&format!("{tag}_{kind}.mp4"), (pw, ph), &info.fps_str);
    Ok(Writer {
        sink,
        photo_video,
        src: (info.transfer.clone(), info.primaries.clone()),
        after: if run.compare.1 { Some(preview("after")?) } else { None },
        before: if run.compare.0 { Some(preview("before")?) } else { None },
        matrix: info.matrix.clone(),
        dither,
        down,
        pv: (pw, ph),
        progress: progress::lines().then(|| Progress { a, thumb: format!("{tag}_last.jpg"), last: None }),
    })
}

/// 읽기 스레드·계산(이 스레드)·저장 스레드·사진 저장 일꾼을 같이 돌림 → 장마다 계산 끝 시각
#[allow(clippy::too_many_arguments)] // 한 조각의 재료를 그대로 넘김(나머지 일은 compute·writer_loop·saver_loop)
fn run_frames(
    src: &Source,
    renderer: &Renderer,
    span: Span,
    fin: &Finish,
    writer: Writer,
    photo_out: Option<PhotoOut>,
    jrx: Receiver<PhotoJob>,
    t0: Instant,
) -> Result<Vec<Instant>> {
    let jrx = Mutex::new(jrx);
    let mut stamps = Vec::new();
    std::thread::scope(|sc| -> Result<()> {
        // 읽기: 뒤 스레드에서 한 장 앞서(깜빡임 곱까지 엔진에 넣고 원본 미리보기를 돌려받음)
        let (rtx, rrx) = sync_channel::<Result<(usize, Vec<u8>)>>(1);
        let feed_down = if fin.compare.0 { fin.down } else { 0 };
        let Span { lo, hi, .. } = span;
        sc.spawn(move || {
            let res = src.feed(renderer, lo, hi, feed_down, |k, pv| rtx.send(Ok((k, pv))).map_err(|_| "멈춤".to_string()));
            if let Err(e) = res {
                let _ = rtx.send(Err(e));
            }
        });
        let (wtx, wrx) = sync_channel::<(Output, Vec<u8>, u64)>(0);
        let wthread = sc.spawn(move || writer_loop(wrx, writer));
        let savers: Vec<_> = photo_out
            .iter()
            .flat_map(|po| (0..crate::source::photo_io_workers(IoKind::Save)).map(|_| sc.spawn(|| saver_loop(&jrx, po))))
            .collect();
        let res = compute(renderer, span, fin, &rrx, wtx, &mut stamps, t0);
        drop(rrx); // 읽기 스레드가 기다리고 있으면 풀어 줌
        let wres = wthread.join().map_err(|_| tr("저장 스레드가 죽었습니다", "Saving thread died").to_string())?;
        // 사진 일꾼이 실패했으면 그 까닭이 먼저(저장 스레드 쪽은 "일꾼이 멈췄습니다"만 앎)
        for h in savers {
            h.join().map_err(|_| tr("사진 저장 일꾼이 죽었습니다", "Photo saving worker died").to_string())??;
        }
        wres.and(res) // 저장이 먼저 멈췄으면 그 까닭이 먼저(계산 쪽은 "저장이 멈췄습니다"만 앎)
    })?;
    Ok(stamps)
}

/// 원본 미리보기를 last 장까지 받아 둠(next = 다음에 받을 장)
fn receive_until(
    rrx: &Receiver<Result<(usize, Vec<u8>)>>,
    raw: &mut BTreeMap<usize, Vec<u8>>,
    next: &mut usize,
    last: usize,
) -> Result<()> {
    while *next <= last {
        let (k, pv) = prof::time("본: 원본 기다림", || rrx.recv())
            .map_err(|_| tr("원본이 예상보다 일찍 끝났습니다", "Source ended earlier than expected").to_string())??;
        raw.insert(k, pv);
        *next += 1;
    }
    Ok(())
}

/// 미리보기가 필요할 때만 SDR 작은 그림
fn sdr_if(want: bool, o: &Output, matrix: &str, down: usize) -> Result<Option<Vec<u8>>> {
    if !want {
        return Ok(None);
    }
    prof::time("저장: 미리보기 만들기", || o.sdr(matrix, down)).map(Some)
}

/// 계산: 원본을 창만큼 받아 가며 장마다 submit, 끝에 flush. 결과는 저장 스레드로(wtx — 끝나면 놓여 저장 스레드가 끝남)
fn compute(
    renderer: &Renderer,
    span: Span,
    fin: &Finish,
    rrx: &Receiver<Result<(usize, Vec<u8>)>>,
    wtx: SyncSender<(Output, Vec<u8>, u64)>,
    stamps: &mut Vec<Instant>,
    t0: Instant,
) -> Result<()> {
    let Span { a, b, lo, hi, half, after } = span;
    let mut raw: BTreeMap<usize, Vec<u8>> = BTreeMap::new();
    let mut next = lo;
    let give = move |o: Output, raw: &mut BTreeMap<usize, Vec<u8>>| -> Result<()> {
        let k = o.frame() as usize;
        let small =
            raw.remove(&k).ok_or_else(|| crate::t!("{k} 장 원본 미리보기가 없습니다", "No source preview for frame {k}"))?;
        let seed = (k - a + 1) as u64; // 장마다 다른 디더 결(파이썬 판과 같은 차례)
        prof::time("본: 저장 넘기기 기다림", || wtx.send((o, small, seed)))
            .map_err(|_| tr("저장이 멈췄습니다", "Saving stopped").to_string())
    };
    // 엔진이 마무리에서 미리보기까지 만들 때: 비교 영상이 없으면 화면 그림 때만(THUMB_EVERY)
    let mut thumb_at: Option<Instant> = None;
    for t in a..b {
        receive_until(rrx, &mut raw, &mut next, (t + after).min(hi - 1))?;
        let pv_now = fin.compare.1 || (progress::lines() && thumb_at.is_none_or(|x| x.elapsed() >= THUMB_EVERY));
        if pv_now && !fin.compare.1 {
            thumb_at = Some(Instant::now());
        }
        let spec = OutSpec {
            bits: OUT_BITS,
            dither: fin.dither,
            seed: (t - a + 1) as u64,
            matrix: fin.matrix,
            down: if pv_now { fin.down as i32 } else { 0 },
        };
        if let Some(o) = prof::time("본: 계산(submit)", || {
            renderer.submit(t as i32, lo as i32, hi as i32, fin.engine_out.then_some(&spec))
        })? {
            give(o, &mut raw)?;
        }
        // 이 장보다 half 넘게 앞선 원본 미리보기는 버림(아직 안 넘긴 앞 장은 남김)
        let keep_from = (t + 1).saturating_sub(half).min(t.saturating_sub(1));
        raw.retain(|&k, _| k >= keep_from);
        stamps.push(Instant::now());
        println!(
            "{}",
            crate::t!(
                "chunk {a}: {t} ({:.1}초/장)",
                "chunk {a}: {t} ({:.1}s/frame)",
                t0.elapsed().as_secs_f64() / (t - a + 1) as f64
            )
        );
    }
    if let Some(o) = prof::time("본: 마지막 계산(flush)", || renderer.flush())? {
        give(o, &mut raw)?;
    }
    Ok(())
}
