//! 원본을 작게 훑기: 열기 화면 큰 그림, 훑기 전 장면 줄 그림, "밝기 먼저 훑기"(전체 밝기·장면 줄 그림)
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Mutex, PoisonError};

use vn::engine::{Image, Result};
use vn::media::{self, MediaInfo};
use vn::photo::PhotoSource;
use vn::source::{Source, SMALL};

use crate::util::{lock, say};

const THUMB_W: usize = 160; // 장면 줄 그림 폭
pub const PIC_W: usize = 1280; // 열기 화면 큰 그림(가운데 장) 폭 언저리
pub(super) const STRIP: usize = 30; // 전체를 훑기 전 장면 줄 그림 수(줄은 폭에 따라 15~20칸)
const MAX_THUMBS: usize = 600; // 이보다 긴 원본은 고르게 건너뛰며
const PHOTO_WORKERS: usize = 4; // 사진 훑기: 이만큼 장을 같이 풂(source.rs 와 같음)

/// 장 k 를 폭 width 언저리 SDR RGB 로 → (높이, 폭, RGB). 영상은 ffmpeg 가 줄여 풂
pub fn picture(src: &Source, k: usize, width: usize) -> Result<(usize, usize, Vec<u8>)> {
    let info = src.info();
    let im = match src {
        Source::Video { path, info } => {
            let w = info.width.min(width);
            let h = (info.height * w / info.width.max(1)).max(2) & !1;
            let cs = media::code_scale(info.bits, info.full_range);
            let mut im = None;
            media::read_codes(path, info, k, 1, Some((w, h)), |_, codes| {
                im = Some(Image::from_codes(&codes, h, w, &cs)?);
                Ok(())
            })?;
            im.ok_or(vn::t!("{}번 장을 못 읽었습니다", "Couldn't read frame {}", k + 1))?
        }
        Source::Photos(ps) => ps.image_w(k, width as i32)?,
    };
    let (h, w) = im.dims();
    Ok((h, w, im.preview(&info.matrix, 1)?))
}

/// 전체를 훑기 전 장면 줄 그림: 고르게 건너뛴 STRIP 장만 작게 → (높이, 폭, 장 번호, RGB).
/// 한 장씩(여럿 같이 풀면 그동안 미리보기가 몇 배 느려짐). 못 읽은 장·크기가 다른 장은 뺌(그 칸은 가까운 그림이 채움)
pub fn strip(src: &Source, stop: &dyn Fn() -> bool) -> Result<(usize, usize, Vec<usize>, Vec<u8>)> {
    let total = src.info().frames;
    let n = STRIP.min(total);
    let (mut th, mut tw, mut got, mut rgb) = (0, 0, Vec::new(), Vec::new());
    for k in (0..n).map(|i| (2 * i + 1) * total / (2 * n)) {
        if stop() {
            return Err(vn::lang::tr("그만둠", "Cancelled").into());
        }
        let (h, w, px) = match picture(src, k, THUMB_W) {
            Ok(p) => p,
            Err(e) => {
                say(&format!("장면 줄 그림 {}번 실패: {e}", k + 1));
                continue;
            }
        };
        if got.is_empty() {
            (th, tw) = (h, w);
        }
        if (h, w) == (th, tw) {
            got.push(k);
            rgb.extend(px);
        }
    }
    Ok((th, tw, got, rgb))
}

/// 자동 훑기 결과: 장마다 작은 선형 밝기·평균 밝기, 장면 줄 그림(RGB)
pub struct Scan {
    pub lumas: Vec<f32>,
    pub t: usize,
    pub sh: usize,
    pub sw: usize,
    pub means: Vec<f64>,
    pub thumbs: Vec<u8>,
    pub thumb_ks: Vec<usize>,
    pub th: usize,
    pub tw: usize,
}

impl Scan {
    fn new(total: usize, (sh, sw): (usize, usize), down: usize) -> Scan {
        Scan {
            lumas: Vec::with_capacity(total * sh * sw),
            t: 0,
            sh,
            sw,
            means: Vec::new(),
            thumbs: Vec::new(),
            thumb_ks: Vec::new(),
            th: sh / down,
            tw: sw / down,
        }
    }

    /// 장 k 의 작은 밝기(+ 장면 줄 그림)를 붙임
    fn push(&mut self, k: usize, l: &[f32], thumb: Option<Vec<u8>>) {
        self.means.push(mean(l));
        self.lumas.extend_from_slice(l);
        if let Some(th) = thumb {
            self.thumbs.extend(th);
            self.thumb_ks.push(k);
        }
    }
}

fn mean(v: &[f32]) -> f64 {
    v.iter().map(|&x| x as f64).sum::<f64>() / v.len().max(1) as f64
}

type Stop<'a> = &'a (dyn Fn() -> bool + Sync);
type Progress<'a> = &'a (dyn Fn(usize, usize) + Sync);

/// 원본 전체를 작게 한 번 훑음. stop() 이 참이면 그만둠(다른 원본을 열었음)
pub fn scan(src: &Source, stop: Stop, progress: Progress) -> Result<Scan> {
    let info = src.info();
    if info.frames == 0 {
        return Err(vn::lang::tr("원본에서 장 수를 알 수 없습니다", "Can't tell the number of frames in the source").into());
    }
    let every = info.frames.div_ceil(MAX_THUMBS);
    match src {
        Source::Video { path, .. } => scan_video(path, info, every, stop, progress),
        Source::Photos(ps) => scan_photos(ps, info, every, stop, progress),
    }
}

/// 영상: ffmpeg 가 SMALL 크기로 줄여 차례로 풂
fn scan_video(path: &str, info: &MediaInfo, every: usize, stop: Stop, progress: Progress) -> Result<Scan> {
    let total = info.frames;
    let (sw, sh) = SMALL;
    let down = (sw / THUMB_W).max(1);
    let cs = media::code_scale(info.bits, info.full_range);
    let mut s = Scan::new(total, (sh, sw), down);
    media::read_codes(path, info, 0, total, Some(SMALL), |k, codes| {
        if stop() {
            return Err(vn::lang::tr("그만둠", "Cancelled").into());
        }
        let im = Image::from_codes(&codes, sh, sw, &cs)?;
        let mut l = vec![0f32; sw * sh];
        im.luma_small(&info.transfer, &info.matrix, &mut l)?;
        let thumb = if k % every == 0 { Some(im.preview(&info.matrix, down)?) } else { None };
        s.push(k, &l, thumb);
        s.t = k + 1;
        progress(k + 1, total);
        Ok(())
    })?;
    Ok(s)
}

/// 사진: 한 장씩 풀어 작게(PHOTO_WORKERS 장 같이). 한 묶음은 같은 크기여야 함
fn scan_photos(ps: &PhotoSource, info: &MediaInfo, every: usize, stop: Stop, progress: Progress) -> Result<Scan> {
    let total = info.frames;
    let first = ps.image(0, true)?;
    let (h, w) = first.dims();
    drop(first);
    let down = (w / THUMB_W).max(1);
    let got = in_parallel(total, stop, progress, |k| {
        let im = ps.image(k, true)?;
        if im.dims() != (h, w) {
            return Err(vn::lang::tr(
                "사진 크기가 다릅니다: 한 묶음은 같은 크기여야 합니다",
                "Photo sizes differ: all photos in a set must be the same size",
            )
            .to_string());
        }
        let mut l = vec![0f32; h * w];
        im.luma_small(&info.transfer, &info.matrix, &mut l)?;
        let thumb = if k % every == 0 { Some(im.preview(&info.matrix, down)?) } else { None };
        Ok((l, thumb))
    })?;
    if stop() {
        return Err(vn::lang::tr("그만둠", "Cancelled").into());
    }
    let mut s = Scan::new(total, (h, w), down);
    for (k, one) in got.into_iter().enumerate() {
        let (l, thumb) = one.ok_or(vn::lang::tr("사진 훑기가 덜 끝났습니다", "Photo scan isn't finished"))?;
        s.push(k, &l, thumb);
    }
    s.t = total;
    Ok(s)
}

/// one(0..total) 을 PHOTO_WORKERS 일꾼이 나눠 함 → 장 차례대로(그만두면 못 한 장은 None). 처음 오류에서 모두 멈춤
fn in_parallel<T: Send>(
    total: usize,
    stop: Stop,
    progress: Progress,
    one: impl Fn(usize) -> Result<T> + Sync,
) -> Result<Vec<Option<T>>> {
    let slots: Vec<Mutex<Option<T>>> = (0..total).map(|_| Mutex::new(None)).collect();
    let (next, finished) = (AtomicUsize::new(0), AtomicUsize::new(0));
    let err = Mutex::new(None);
    std::thread::scope(|sc| {
        for _ in 0..PHOTO_WORKERS {
            sc.spawn(|| loop {
                let k = next.fetch_add(1, Ordering::Relaxed);
                if k >= total || stop() || lock(&err).is_some() {
                    return;
                }
                match one(k) {
                    Ok(v) => *lock(&slots[k]) = Some(v),
                    Err(e) => {
                        *lock(&err) = Some(e);
                        return;
                    }
                }
                progress(finished.fetch_add(1, Ordering::Relaxed) + 1, total);
            });
        }
    });
    if let Some(e) = err.into_inner().unwrap_or_else(PoisonError::into_inner) {
        return Err(e);
    }
    Ok(slots.into_iter().map(|m| m.into_inner().unwrap_or_else(PoisonError::into_inner)).collect())
}
