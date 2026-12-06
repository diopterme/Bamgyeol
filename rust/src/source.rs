//! 원본: 영상 파일 또는 사진 폴더 — 분석용 작은 밝기, 하늘 지도용 장, 조각 처리용 장 넣기를 같은 모양으로.
use std::path::Path;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::mpsc::{sync_channel, Receiver};
use std::sync::Mutex;

use crate::engine::{Image, Renderer, Result};
use crate::lang::tr;
use crate::media::{self, MediaInfo};
use crate::photo::PhotoSource;
use crate::prof;

pub const SMALL: (usize, usize) = (512, 288); // 영상 분석 크기
/// RAW 원본은 한 장 다듬기 약하게(lab/jobs.py SOURCE_LUMA_AMOUNT 와 같은 값)
const RAW_LUMA_AMOUNT: f64 = 0.5;

/// 화면·명령줄이 준 설정(바꾼 값만)에 원본 종류 기본값을 채운 새 값. 사용자가 준 값은 그대로
pub fn with_source_defaults(src: &Source, settings: &serde_json::Value) -> serde_json::Value {
    let mut v = settings.clone();
    if !src.is_video() {
        let luma = if src.info().kind == "raw" { RAW_LUMA_AMOUNT } else { 1.0 };
        if let Some(o) = v.as_object_mut() {
            o.entry("luma_amount").or_insert(luma.into());
        }
    }
    v
}

/// 풀기 일꾼이 넘기는 것: (장, 원본 미리보기)
type Decoded = Result<(Image, Vec<u8>)>;
const PHOTO_SMALL_WORKERS: usize = 4; // 사진 분석: 이만큼 장을 같이 풂(photo_seq.read 작게 = 4장 앞서)

pub enum Source {
    Video { path: String, info: MediaInfo },
    Photos(PhotoSource),
}

impl Source {
    /// 영상 파일 · 사진 폴더
    pub fn open(p: &str) -> Result<Source> {
        Self::open_known(p, None)
    }

    /// known = 본 프로세스가 이미 연 정보(영상을 다시 세거나 사진 첫 장을 다시 풀지 않음)
    pub fn open_known(p: &str, known: Option<MediaInfo>) -> Result<Source> {
        if Path::new(p).is_dir() {
            return Ok(Source::Photos(PhotoSource::open_known(p, known)?));
        }
        if Path::new(p).is_file() {
            let info = match known {
                Some(i) => i,
                None => media::probe_video(p)?,
            };
            return Ok(Source::Video { path: p.to_string(), info });
        }
        Err(crate::t!("영상 파일도 사진 폴더도 아닙니다: {p}", "Not a video file or a photo folder: {p}"))
    }

    pub fn info(&self) -> &MediaInfo {
        match self {
            Source::Video { info, .. } => info,
            Source::Photos(ps) => &ps.info,
        }
    }

    pub fn info_mut(&mut self) -> &mut MediaInfo {
        match self {
            Source::Video { info, .. } => info,
            Source::Photos(ps) => &mut ps.info,
        }
    }

    pub fn is_video(&self) -> bool {
        matches!(self, Source::Video { .. })
    }

    /// 장마다 저장 이름(확장자 빼고): 사진은 원본 이름, 영상은 <영상 이름>_000001 …(1부터)
    pub fn stems(&self) -> Vec<String> {
        match self {
            Source::Photos(ps) => {
                ps.files.iter().map(|f| f.file_stem().unwrap_or_default().to_string_lossy().into_owned()).collect()
            }
            Source::Video { path, info } => {
                let stem = Path::new(path).file_stem().map_or("frame".into(), |s| s.to_string_lossy().into_owned());
                (1..=info.frames).map(|k| format!("{stem}_{k:06}")).collect()
            }
        }
    }

    /// 분석용 선형 밝기 [start, start+count) → (밝기들, 장 수, 높이, 폭). progress(다 읽은 장 수) 가 Err 면 그만둠
    pub fn small_lumas(
        &self,
        start: usize,
        count: usize,
        progress: &(dyn Fn(usize) -> Result<()> + Sync),
    ) -> Result<(Vec<f32>, usize, usize, usize)> {
        let info = self.info();
        let (transfer, matrix) = (info.transfer.as_str(), info.matrix.as_str());
        match self {
            Source::Video { path, info } => {
                let (sw, sh) = SMALL;
                let n = sw * sh;
                let cs = media::code_scale(info.bits, info.full_range);
                let mut lumas = vec![0f32; count * n];
                let mut t = 0;
                media::read_codes(path, info, start, count, Some(SMALL), |k, codes| {
                    let i = k - start;
                    Image::from_codes(&codes, sh, sw, &cs)?.luma_small(transfer, matrix, &mut lumas[i * n..(i + 1) * n])?;
                    t = i + 1;
                    progress(t)
                })?;
                lumas.truncate(t * n);
                Ok((lumas, t, sh, sw))
            }
            Source::Photos(ps) => photo_small_lumas(ps, transfer, matrix, start, count, progress),
        }
    }

    /// [lo, lo+n) 장 중 keep(i) 인 것만 풀고 나머지는 None (하늘 지도·미리보기용). 영상은 ffmpeg 하나로(어차피 다 들고 있음)
    pub fn images(&self, lo: usize, n: usize, keep: &dyn Fn(usize) -> bool) -> Result<Vec<Option<Image>>> {
        self.images_down(lo, n, keep, 1)
    }

    /// images 와 같고 f > 1 이면 장마다 바로 f×f 칸 평균으로 줄임(큰 장 여러 개를 원래 크기로 같이 들지 않게)
    pub fn images_down(&self, lo: usize, n: usize, keep: &dyn Fn(usize) -> bool, f: usize) -> Result<Vec<Option<Image>>> {
        let down = |im: Image| if f > 1 { im.down(f) } else { Ok(im) };
        match self {
            Source::Video { path, info } => {
                let cs = media::code_scale(info.bits, info.full_range);
                let mut out = Vec::new();
                media::read_codes_by(path, info, lo, n, None, usize::MAX, |k, codes| {
                    out.push(if keep(k - lo) {
                        Some(down(Image::from_codes(&codes, info.height, info.width, &cs)?)?)
                    } else {
                        None
                    });
                    Ok(())
                })?;
                Ok(out)
            }
            Source::Photos(ps) => {
                (0..n)
                    .map(|i| {
                        if keep(i) && lo + i < ps.files.len() {
                            ps.image(lo + i, false).and_then(down).map(Some)
                        } else {
                            Ok(None)
                        }
                    })
                    .collect()
            }
        }
    }

    /// 조각 처리: [lo, hi) 장을 차례로 엔진에 넣고(깜빡임 곱까지) 원본 미리보기를 send 로
    pub fn feed(
        &self,
        r: &Renderer,
        lo: usize,
        hi: usize,
        down: usize,
        send: impl FnMut(usize, Vec<u8>) -> Result<()>,
    ) -> Result<()> {
        match self {
            Source::Video { path, info } => feed_video(path, info, r, lo, hi, down, send),
            Source::Photos(ps) => feed_photos(ps, r, lo, hi, down, send),
        }
    }
}

/// 영상: ffmpeg 에서 받기(다른 스레드, 한 장 앞서)와 엔진에 넣기(깜빡임 곱·별 자리)를 겹침(값 같음, 장 순서 그대로)
fn feed_video(
    path: &str,
    info: &MediaInfo,
    r: &Renderer,
    lo: usize,
    hi: usize,
    down: usize,
    mut send: impl FnMut(usize, Vec<u8>) -> Result<()>,
) -> Result<()> {
    let cs = media::code_scale(info.bits, info.full_range);
    let (h, w) = (info.height, info.width);
    prof::time("읽기 스레드 전체", || {
        std::thread::scope(|sc| {
            let (tx, rx) = sync_channel::<(usize, Vec<u16>)>(1);
            // 조각 하나를 ffmpeg 하나로(다시 띄우는 시간을 아낌). 큰 장은 한 장 안만 나눠 풀어
            // ffmpeg 가 장을 미리 쌓지 않고, 받는 쪽이 한 장 앞서만 받아 파이프가 막아 둠
            let reader = sc.spawn(move || {
                media::read_codes_by(path, info, lo, hi - lo, None, usize::MAX, |k, codes| {
                    prof::time("읽기: ffmpeg 넘기기 기다림", || tx.send((k, codes))).map_err(|_| "멈춤".to_string())
                })
            });
            let fed = (|| -> Result<()> {
                for (k, codes) in rx.iter() {
                    let mut pv = vec![0u8; h.checked_div(down).map_or(0, |ph| ph * (w / down) * 3)]; // 0 = 안 만듦
                    prof::time("읽기: 엔진에 넣기(add)", || {
                        r.add_codes(k as i32, &codes, h, w, &cs, &info.matrix, down, &mut pv)
                    })?;
                    prof::time("읽기: 넘기기 기다림", || send(k, pv))?;
                }
                Ok(())
            })();
            drop(rx); // 넣기가 멈췄으면 받기도 풀어 줌
            let read = reader.join().map_err(|_| tr("영상 읽기 스레드가 죽었습니다", "Video reading thread died").to_string())?;
            fed.and(if read.as_ref().is_err_and(|e| e == "멈춤") { Ok(()) } else { read })
        })
    })
}

/// 사진: 풀기 일꾼들이 장을 돌아가며(일꾼 j = lo+j, lo+j+N, …) 풀고, 여기서는 차례대로 받아 엔진에 넣음
fn feed_photos(
    ps: &PhotoSource,
    r: &Renderer,
    lo: usize,
    hi: usize,
    down: usize,
    mut send: impl FnMut(usize, Vec<u8>) -> Result<()>,
) -> Result<()> {
    prof::time("읽기 스레드 전체", || {
        std::thread::scope(|sc| {
            let n = photo_dec_workers(ps.raw);
            let rxs: Vec<Receiver<Decoded>> = (0..n)
                .map(|j| {
                    let (tx, rx) = sync_channel(0);
                    sc.spawn(move || {
                        for k in (lo + j..hi).step_by(n) {
                            let r = prof::time("읽기: 사진 풀기", || ps.image(k, false)).and_then(|im| {
                                let pv = if down == 0 {
                                    Vec::new()
                                } else {
                                    prof::time("읽기: 원본 미리보기", || im.preview(&ps.info.matrix, down))?
                                };
                                Ok((im, pv))
                            });
                            let failed = r.is_err();
                            if tx.send(r).is_err() || failed {
                                return;
                            }
                        }
                    });
                    rx
                })
                .collect();
            for k in lo..hi {
                let (im, pv) = rxs[(k - lo) % n]
                    .recv()
                    .map_err(|_| tr("사진 풀기 일꾼이 멈췄습니다", "Photo decoding worker stopped").to_string())??;
                prof::time("읽기: 엔진에 넣기(add)", || r.add(k as i32, im))?;
                prof::time("읽기: 넘기기 기다림", || send(k, pv))?;
            }
            Ok(())
        })
    })
}

/// 사진 풀기 일꾼 수: RAW 는 코어가 적은 기계에서도 2명 — RAW 풀기가 계산만큼 길어 1명이면 계산이 원본을 기다림.
/// JXL 등은 2명이면 계산과 코어를 다퉈 더 느려 그대로(docs/performance.md)
pub fn photo_dec_workers(raw: bool) -> usize {
    let auto = photo_io_workers(IoKind::Decode);
    if raw && std::env::var(IoKind::Decode.env()).is_err() {
        auto.max(RAW_DEC_WORKERS)
    } else {
        auto
    }
}
const RAW_DEC_WORKERS: usize = 2;

/// 사진 풀기·저장 일꾼 수: 논리 코어가 많은 기계만 풀기 2명·저장 3명. 코어가 적으면 일꾼이 계산과 코어를 다퉈 오히려 느려짐
/// (docs/performance.md).
/// 환경 변수 VN_PHOTO_DEC·VN_PHOTO_SAVE 는 시험용으로 수를 바꿔 볼 때.
pub fn photo_io_workers(kind: IoKind) -> usize {
    let auto = match (crate::render::cpu_count() >= crate::render::FEW_CORES, kind) {
        (false, _) => 1,
        (true, IoKind::Save) => 3,
        (true, IoKind::Decode) => 2,
    };
    std::env::var(kind.env()).ok().and_then(|v| v.parse().ok()).unwrap_or(auto)
}

/// 사진 일꾼 종류: 원본 풀기 / 결과 저장
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum IoKind {
    Decode,
    Save,
}

impl IoKind {
    /// 시험용으로 일꾼 수를 바꾸는 환경 변수
    pub const fn env(self) -> &'static str {
        match self {
            IoKind::Decode => "VN_PHOTO_DEC",
            IoKind::Save => "VN_PHOTO_SAVE",
        }
    }
}

/// 메모리 계획용: 원본 종류(MediaInfo.kind)에서 풀기·저장 일꾼 중 많은 쪽
pub fn plan_io_workers(kind: &str) -> usize {
    photo_dec_workers(kind == "raw").max(photo_io_workers(IoKind::Save))
}
/// 사진 k 장의 분석용 밝기를 out 에(크기가 첫 장과 다르면 오류)
fn small_luma_of(
    ps: &PhotoSource,
    k: usize,
    dims: (usize, usize),
    (transfer, matrix): (&str, &str),
    out: &mut [f32],
) -> Result<()> {
    let im = ps.image(k, true)?;
    if im.dims() != dims {
        return Err(tr(
            "사진 크기가 다릅니다: 한 묶음은 같은 크기여야 합니다",
            "Photo sizes differ: all photos in a sequence must be the same size",
        )
        .to_string());
    }
    im.luma_small(transfer, matrix, out)
}

/// 사진 묶음 분석용 밝기: 첫 장으로 크기를 알고 나머지는 일꾼 여럿이 나눠 읽음
fn photo_small_lumas(
    ps: &PhotoSource,
    transfer: &str,
    matrix: &str,
    start: usize,
    count: usize,
    progress: &(dyn Fn(usize) -> Result<()> + Sync),
) -> Result<(Vec<f32>, usize, usize, usize)> {
    let count = count.min(ps.files.len().saturating_sub(start));
    if count == 0 {
        return Err(tr("사진이 없습니다", "No photos found").into());
    }
    let first = ps.image(start, true)?;
    let (h, w) = first.dims();
    let n = h * w;
    let mut lumas = vec![0f32; count * n];
    first.luma_small(transfer, matrix, &mut lumas[..n])?;
    drop(first);
    progress(1)?;
    let (next, finished) = (AtomicUsize::new(1), AtomicUsize::new(1));
    let slots: Vec<Mutex<&mut [f32]>> = lumas[n..].chunks_mut(n).map(Mutex::new).collect();
    let err = Mutex::new(None);
    std::thread::scope(|sc| {
        for _ in 0..PHOTO_SMALL_WORKERS {
            sc.spawn(|| loop {
                let i = next.fetch_add(1, Ordering::Relaxed);
                if i >= count || err.lock().unwrap().is_some() {
                    return;
                }
                let r = small_luma_of(ps, start + i, (h, w), (transfer, matrix), &mut slots[i - 1].lock().unwrap())
                    .and_then(|_| progress(finished.fetch_add(1, Ordering::Relaxed) + 1));
                if let Err(e) = r {
                    *err.lock().unwrap() = Some(e);
                    return;
                }
            });
        }
    });
    drop(slots);
    if let Some(e) = err.into_inner().unwrap() {
        return Err(e);
    }
    Ok((lumas, count, h, w))
}
