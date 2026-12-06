//! 열린 원본 하나: 보는 장 근처만 작게 훑어 깜빡임·하늘 지도 → 미리보기 세션(엔진 vn_preview). 전체 훑기(장면 줄 그림·밝기
//! 그래프·전체로 잰 깜빡임)는 사용자가 "밝기 먼저 훑기" 를 고를 때만(열자마자 바로 작업할 수 있게).
//! 미리보기 값은 렌더와 같게: 깜빡임 곱은 같은 분석(A·B 깜빡임 손잡이가 다르면 각자 것), 하늘 지도는 렌더처럼 반정밀도로
//! 반올림해 씀, 카메라가 움직이면 렌더처럼 조각 첫 장 지도를 땅 밀림만큼 옮겨 씀.
mod flicker;
mod scan;
mod sky;
#[cfg(test)]
mod tests;

use std::collections::BTreeSet;

use serde_json::{json, Value};
use vn::engine::{self, Pixels, Preview, PreviewSetup, Result, Settings};
use vn::media;
use vn::source::{with_source_defaults, Source};

use flicker::{flicker_sig, near_span, Flicker, Near};
pub use scan::{picture, scan, strip, Scan, PIC_W};
use sky::{as_half, SkyState};

// 빠른 미리보기: 이보다 큰 원본은 정수배로 줄여 4K 이하에서 계산(8K = 1/2, 9K = 1/3).
// 화면에서 "원래 크기로" 를 켜면 원래 크기 = 완성본과 같은 값
const FAST_PIXELS: usize = 4096 * 2304;

/// 화면이 보낸 설정(바꾼 값만) → 엔진 설정. 원본 종류 기본값은 vn-render 와 같은 규칙 하나로(미리보기 = 완성본)
pub fn settings_for(src: &Source, v: &Value) -> Result<Settings> {
    Settings::from_json(&with_source_defaults(src, v))
}

pub fn info_json(path: &str, src: &Source) -> Value {
    let i = src.info();
    let name = std::path::Path::new(path.trim_end_matches(['/', '\\']))
        .file_name()
        .map_or(path.to_string(), |n| n.to_string_lossy().into_owned());
    json!({"path": path, "name": name, "kind": i.kind, "width": i.width, "height": i.height, "frames": i.frames,
           "fps": i.fps, "bits": i.bits, "primaries": i.primaries, "transfer": i.transfer, "matrix": i.matrix,
           "format": i.format, "untagged": i.untagged})
}

/// 미리보기에 넣어 둔 분석: 깜빡임 손잡이
type Pushed = String;
/// 장 안 네모 (x, y, 폭, 높이)
pub type Rect = (i32, i32, i32, i32);
/// 미리보기 영역 결과 (그림, 높이, 폭, 그림이 덮는 원래 크기 영역)
pub type Region<T> = (T, usize, usize, Rect);

pub struct Session {
    pub src: Source,
    pub path: String,
    pub n: usize,                               // 장 수
    pub full: Option<Scan>,                     // "밝기 먼저 훑기" 끝 = 전체 훑기
    near: Near,                                 // 그전: 보는 장 근처만 훑은 것
    fl: Flicker,                                // 지금 설정(A) — 그래프·칸 겹쳐 보기도 이것
    other: Option<Flicker>,                     // B 의 깜빡임 손잡이가 다르면 그것
    sky: Option<Vec<f32>>,                      // 하늘 지도(영상 내내 하나)
    pub moves: bool,                            // 카메라가 움직임: 별 정렬이면 화면이 노란 줄로 알림(하늘 지도는 안 따라감)
    sky_edit: Option<(Vec<f32>, usize, usize)>, // 손으로 고친 하늘 본 격자(값, 높이, 폭) — 고치면 sky = 이것을 키운 것
    sky_dirty: bool,                            // 하늘 지도가 바뀜 → 다음 결과 미리보기 전에 기억한 결과를 버림
    sky_undo: Vec<SkyState>,                    // 준비 탭 되돌리기(붓질·다시 찾기 한 번 = 하나, SKY_UNDO 개까지)
    sky_redo: Vec<SkyState>,
    sky_motion: Option<(Vec<f64>, usize)>, // 준비 탭에서 잰 하늘 움직임(설정 sky_hold 일 때 씀)과 잰 장
    steady: Option<Vec<u8>>,               // 제자리 물체(원래 크기, 렌더 분석과 같은 장으로 찾음) — 작업에도 그대로 넘김
    pushed: Pushed,
    pub fast: usize,         // 빠른 미리보기 배수(4K 이하면 1)
    scale: usize,            // 지금 미리보기 배수(1 = 원래 크기)
    fixed: Option<Vec<f64>>, // 손으로 잰 노이즈 기록 — 원래 크기에서만 미리보기에 씀(줄인 장의 노이즈는 크기가 다름)
    preview: Preview,
    loaded: BTreeSet<i32>,
    want: (usize, i32, i32), // (보는 장, 이 장에서 지금까지 필요했던 가장 큰 앞쪽·뒤쪽 장 수)
    parked: Option<Parked>,  // 다른 크기 미리보기(빠른 ↔ 원래 크기를 오갈 때 장을 다시 풀지 않게)
}

/// 쉬는 쪽 크기의 미리보기 세션(대략 그림 먼저 → 원래 크기 순서로 번갈아 부름)
struct Parked {
    preview: Preview,
    scale: usize,
    loaded: BTreeSet<i32>,
    want: (usize, i32, i32),
    pushed: Pushed,
}

/// 빠른 미리보기 배수: 줄인 크기가 FAST_PIXELS 이하가 되는 가장 작은 정수
fn fast_scale(w: usize, h: usize) -> usize {
    (1..).find(|f| (w / f) * (h / f) <= FAST_PIXELS).unwrap_or(1)
}

/// 영역(원래 크기 x·y·w·h)이 장 안인지. 화면은 장 끝에서 줄임(down) 한 칸까지 넘겨 보낼 수 있어 그만큼은 받음 —
/// 이 검사가 없으면 터무니없는 크기에서 그림 자리를 잡다 패닉함
fn rect_fits((x, y, w, h): Rect, down: i32, fw: usize, fh: usize) -> bool {
    let inside = |a: i32, len: i32, max: usize| a >= 0 && len >= 1 && a as i64 + len as i64 <= max as i64 + down as i64;
    down >= 1 && down as usize <= fw.max(fh) && inside(x, w, fw) && inside(y, h, fh)
}

/// 하늘 지도(h·w)를 f×f 칸 평균으로 → (값, 높이, 폭)
fn down_plane(v: &[f32], h: usize, w: usize, f: usize) -> (Vec<f32>, usize, usize) {
    let (oh, ow) = (h / f, w / f);
    let mut out = Vec::with_capacity(oh * ow);
    for y in 0..oh {
        for x in 0..ow {
            let s: f32 =
                (0..f).flat_map(|dy| (0..f).map(move |dx| (dy, dx))).map(|(dy, dx)| v[(y * f + dy) * w + x * f + dx]).sum();
            out.push(s / (f * f) as f32);
        }
    }
    (out, oh, ow)
}

/// 0/1 지도를 1/f 크기로: 칸 안에 하나라도 있으면 1(줄인 미리보기에서도 물체 둘레를 빼게)
fn down_mask(m: &[u8], h: usize, w: usize, f: usize) -> (Vec<u8>, usize, usize) {
    let (oh, ow) = (h / f, w / f);
    let any = |y: usize, x: usize| (0..f).any(|dy| m[(y * f + dy) * w + x * f..][..f].iter().any(|&v| v != 0));
    ((0..oh).flat_map(|y| (0..ow).map(move |x| u8::from(any(y, x)))).collect(), oh, ow)
}

/// 미리보기 세션에 넣는 분석(깜빡임 곱·칸 곱·하늘 지도). 미리보기는 영상 전체 = 조각 하나(start 0), 하늘 지도는 안 옮김
fn setup<'a>(
    info: &'a media::MediaInfo,
    g: &'a [f64],
    cells: &'a [f64],
    cells_n: usize,
    sky: Option<(&'a [f32], usize, usize)>,
) -> PreviewSetup<'a> {
    PreviewSetup {
        transfer: &info.transfer,
        matrix: &info.matrix,
        start: 0,
        g,
        cells: Some((cells, cells_n)),
        sky,
        sky_key: None,
        sky_drift: (0.0, 0.0),
    }
}

// BT.2020 선형 → Display P3 선형(둘 다 D65)
const BT2020_TO_P3: [[f32; 3]; 3] =
    [[1.3435783, -0.2821797, -0.0613986], [-0.0652975, 1.0757879, -0.0104905], [0.0028218, -0.0195985, 1.0167767]];

/// 선형 BT.2020(1 = 보통 흰색) → WebGPU rgba16float 캔버스(display-p3, 톤 매핑 extended)가 받는 값:
/// P3 로 옮기고 sRGB 곡선을 1 넘는 쪽·음수 쪽까지 이어 씀(확장 sRGB). 화면(hdr.ts)과 같은 약속
fn p3_extended_f16(lin: &[f32]) -> Vec<u8> {
    let enc = |x: f32| {
        let a = x.abs();
        let v = if a <= 0.0031308 { 12.92 * a } else { 1.055 * a.powf(1.0 / 2.4) - 0.055 };
        v.copysign(x)
    };
    let mut out = Vec::with_capacity(lin.len() / 3 * 8);
    for p in lin.chunks_exact(3) {
        for row in &BT2020_TO_P3 {
            let v = enc(row[0] * p[0] + row[1] * p[1] + row[2] * p[2]);
            out.extend(half::f16::from_f32(v).to_le_bytes());
        }
        out.extend(half::f16::ONE.to_le_bytes());
    }
    out
}

/// 열 때 하늘 쪽으로 찾는 것
struct Opened {
    sky: Vec<f32>,
    moves: bool,             // 카메라가 움직임
    steady: Option<Vec<u8>>, // 제자리 물체(원래 크기)
}

/// 근처 [a, z) 밝기 훑기와 하늘 지도를 같이 — 둘 다 장 풀기가 대부분. 하늘 지도는 렌더 분석과 같은 처음 자동 칠·같은 계산
/// (짧은 묶음도 렌더처럼) → (근처, 하늘 쪽)
fn near_and_sky(
    src: &Source,
    (a, z): (usize, usize),
    step: &(dyn Fn(&str, usize, usize) + Sync),
    stop: &(dyn Fn() -> bool + Sync),
) -> Result<(Near, Opened)> {
    let n = src.info().frames;
    let gone = || if stop() { Err(vn::lang::tr("그만둠", "Cancelled").to_string()) } else { Ok(()) };
    let mut near = Near::default();
    step("luma", 0, z - a);
    let (near_res, sky_res) = std::thread::scope(|sc| {
        let sky = sc.spawn(|| -> Result<Opened> {
            let (sky, moves) = vn::render::auto_sky_map_until(src, 0, n, &stop)?;
            // 렌더 분석이 고르는 장(원본 3/4 지점) 둘레로 — 미리보기·완성본이 같은 것을 씀
            let steady = if moves { None } else { vn::render::steady_near(src, 0, n, n * 3 / 4)? };
            Ok(Opened { sky, moves, steady })
        });
        let near_res = near.ensure(src, a, z, &|d, all| {
            step("luma", d, all);
            gone()
        });
        if near_res.is_ok() {
            step("sky", 0, 0); // 하늘 지도는 처음부터 같이 돌았음 — 남은 것을 기다림
        }
        (near_res, sky.join().unwrap_or_else(|_| Err(vn::lang::tr("하늘 지도 스레드 오류", "Sky mask thread error").into())))
    });
    near_res?;
    let opened = sky_res?;
    gone()?;
    Ok((near, opened))
}

impl Session {
    /// 열기: 장 t(화면이 처음 보는 장) 근처 작은 밝기 → 깜빡임 곱 + 하늘 지도 + 미리보기 세션.
    /// step(단계, 한 장, 장 수) — "luma" 는 읽을 때마다. stop() 이 참이면 그만둠(하늘 지도는 하던 장을 마저 풂)
    pub fn build(
        path: &str,
        src: Source,
        s: &Settings,
        t: usize,
        step: &(dyn Fn(&str, usize, usize) + Sync),
        stop: &(dyn Fn() -> bool + Sync),
    ) -> Result<Session> {
        let n = src.info().frames;
        if n == 0 {
            return Err(vn::lang::tr("원본에서 장 수를 알 수 없습니다", "Can't tell the number of frames in the source").into());
        }
        let r = s.reach() as usize;
        let (lo, hi) = (t.min(n - 1).saturating_sub(r), (t + r).min(n - 1));
        let (near, Opened { sky, moves, steady }) = near_and_sky(&src, near_span(lo, hi, n), step, stop)?;
        let info = src.info();
        let sky = as_half(sky);
        step("flicker", 0, 0);
        let mut fl = Flicker::empty(n, near.dims, s)?;
        fl.fill(&near, s, lo, hi)?;
        let mut preview = Preview::new(&setup(info, &fl.g, &fl.cells, fl.cells_n(), Some((&sky, info.height, info.width))))?;
        preview.steady(steady.as_deref().map(|m| (m, info.height, info.width)))?; // 처음은 원래 크기(scale 1)
        let pushed = fl.key();
        let fast = fast_scale(info.width, info.height);
        Ok(Session {
            src,
            path: path.to_string(),
            n,
            full: None,
            near,
            fl,
            other: None,
            sky: Some(sky),
            moves,
            sky_edit: None,
            sky_dirty: false,
            sky_undo: Vec::new(),
            sky_redo: Vec::new(),
            sky_motion: None,
            steady,
            pushed,
            fast,
            scale: 1,
            fixed: None,
            preview,
            loaded: BTreeSet::new(),
            want: (usize::MAX, 0, 0),
            parked: None,
        })
    }

    /// 미리보기를 1/f 크기로. 넣어 둔 장·기억한 결과가 크기마다 달라 크기마다 세션 하나 — 지금 것은 세워 두고,
    /// 세워 둔 것이 그 크기면 다시 씀(아니면 새로)
    fn use_scale(&mut self, f: usize) -> Result<()> {
        if f == self.scale {
            return Ok(());
        }
        let next = match self.parked.take() {
            Some(p) if p.scale == f => p,
            // 빈 pushed = 다음 prepare 가 이 크기 하늘 지도로 넣게
            _ => Parked {
                preview: self.fresh_preview(&self.fl, f)?,
                scale: f,
                loaded: BTreeSet::new(),
                want: (usize::MAX, 0, 0),
                pushed: String::new(),
            },
        };
        self.parked = Some(Parked {
            preview: std::mem::replace(&mut self.preview, next.preview),
            scale: std::mem::replace(&mut self.scale, next.scale),
            loaded: std::mem::replace(&mut self.loaded, next.loaded),
            want: std::mem::replace(&mut self.want, next.want),
            pushed: std::mem::replace(&mut self.pushed, next.pushed),
        });
        Ok(())
    }

    /// 빈 미리보기 세션(1/f 크기, 하늘 지도는 다음 prepare 가 넣음)
    fn fresh_preview(&self, fl: &Flicker, f: usize) -> Result<Preview> {
        let info = self.src.info();
        let mut preview = Preview::new(&setup(info, &fl.g, &fl.cells, fl.cells_n(), None))?;
        if f == 1 {
            preview.fix_profiles(self.fixed.as_deref())?;
        }
        preview.hold_sky(self.sky_motion.as_ref().map(|(v, _)| &v[..]))?;
        Ok(preview)
    }

    /// 기억한 결과·넣어 둔 장을 버리고 새 미리보기 세션(미리보기 엔진은 기억한 결과를 설정·장으로만 찾아 하늘 지도가 바뀐 것을 모름)
    fn forget_results(&mut self) -> Result<()> {
        let preview = self.fresh_preview(&self.fl, self.scale)?;
        self.reset_preview(preview);
        self.sky_dirty = false;
        Ok(())
    }

    /// 새 미리보기 세션으로 바꿈: 넣어 둔 장·세워 둔 다른 크기·넣어 둔 분석은 버림
    fn reset_preview(&mut self, preview: Preview) {
        self.preview = preview;
        self.loaded.clear();
        self.want = (usize::MAX, 0, 0);
        self.parked = None;
        self.pushed = String::new();
    }

    /// "밝기 먼저 훑기" 끝: 깜빡임을 전체로 잰 값으로 바꾸고 미리보기를 새로(기억한 결과는 근처로 잰 값으로 만든 것)
    pub fn install_scan(&mut self, scan: Scan, s: &Settings) -> Result<()> {
        let fl = Flicker::measure(&scan, s)?;
        let preview = self.fresh_preview(&fl, self.scale)?;
        self.n = scan.t;
        self.full = Some(scan);
        self.near = Near::default();
        self.fl = fl;
        self.other = None;
        self.reset_preview(preview);
        Ok(())
    }

    /// 설정 s 의 새 깜빡임 곱: 전체를 훑었으면 전체로, 아니면 빈 것(묶음은 쓸 때 잼)
    fn new_flicker(&self, s: &Settings) -> Result<Flicker> {
        match &self.full {
            Some(sc) => Flicker::measure(sc, s),
            None => Flicker::empty(self.n, self.near.dims, s),
        }
    }

    /// 전체를 훑기 전: 설정 s 로 [lo, hi] 장의 깜빡임 곱을 쓸 수 있게 근처를 훑고 묶음을 잼
    fn ensure_near(&mut self, s: &Settings, lo: usize, hi: usize) -> Result<()> {
        if self.full.is_some() {
            return Ok(());
        }
        let (a, z) = near_span(lo, hi, self.n);
        self.near.ensure(&self.src, a, z, &|_, _| Ok(()))?;
        let sig = flicker_sig(s);
        if sig == self.fl.sig {
            return self.fl.fill(&self.near, s, lo, hi);
        }
        if self.other.as_ref().is_none_or(|o| o.sig != sig) {
            self.other = Some(self.new_flicker(s)?);
        }
        self.other.as_mut().unwrap().fill(&self.near, s, lo, hi)
    }

    /// 지금 설정(A)의 깜빡임 손잡이가 바뀌었으면 다시 잼(작은 밝기는 들고 있어 빠름) — 그래프·칸 겹쳐 보기용
    pub fn ensure_flicker(&mut self, s: &Settings) -> Result<()> {
        let sig = flicker_sig(s);
        if sig == self.fl.sig {
            return Ok(());
        }
        let new = match self.other.take() {
            Some(o) if o.sig == sig => o,
            o => {
                self.other = o;
                self.new_flicker(s)?
            }
        };
        self.other = Some(std::mem::replace(&mut self.fl, new));
        Ok(())
    }

    /// 설정 s 의 깜빡임 곱(A 것이 아니면 B 자리에 잼)
    fn flicker_for(&mut self, s: &Settings) -> Result<&Flicker> {
        let sig = flicker_sig(s);
        if sig == self.fl.sig {
            return Ok(&self.fl);
        }
        if self.other.as_ref().is_none_or(|o| o.sig != sig) {
            self.other = Some(self.new_flicker(s)?);
        }
        Ok(self.other.as_ref().unwrap())
    }

    /// 장 t 를 설정 s 로 볼 분석(깜빡임 곱)을 미리보기에 넣음. 이미 들어 있으면 그대로
    fn prepare(&mut self, s: &Settings, t: usize) -> Result<()> {
        let r = s.reach() as usize;
        self.ensure_near(s, t.saturating_sub(r), (t + r).min(self.n - 1))?;
        let key = self.flicker_for(s)?.key();
        if self.pushed == key {
            return Ok(());
        }
        let fl = self.flicker_for(s)?;
        let (g, cells, cn) = (fl.g.clone(), fl.cells.clone(), fl.cells_n());
        let info = self.src.info();
        let small;
        let sky = match self.sky.as_deref() {
            Some(v) if self.scale > 1 => {
                small = down_plane(v, info.height, info.width, self.scale);
                Some((&small.0[..], small.1, small.2))
            }
            v => v.map(|v| (v, info.height, info.width)),
        };
        self.preview.set_analysis(&setup(info, &g, &cells, cn, sky))?;
        let steady = self.steady.as_deref().map(|m| down_mask(m, info.height, info.width, self.scale));
        self.preview.steady(steady.as_ref().map(|(m, h, w)| (&m[..], *h, *w)))?;
        self.pushed = key;
        Ok(())
    }

    /// [lo, hi) 원본 장을 미리보기에 넣어 두고 밖은 놓음
    fn ensure_frames(&mut self, lo: i32, hi: i32) -> Result<()> {
        self.preview.keep(lo, hi)?; // 먼저 놓아 큰 장이 쌓이지 않게
        self.loaded.retain(|k| (lo..hi).contains(k));
        let missing: BTreeSet<i32> = (lo..hi).filter(|k| !self.loaded.contains(k)).collect();
        if let (Some(&a), Some(&b)) = (missing.first(), missing.last()) {
            let imgs =
                self.src.images_down(a as usize, (b - a + 1) as usize, &|j| missing.contains(&(a + j as i32)), self.scale)?;
            for (j, im) in imgs.into_iter().enumerate() {
                if let Some(im) = im {
                    self.preview.add(a + j as i32, im)?;
                }
            }
        }
        self.loaded = (lo..hi).collect();
        Ok(())
    }

    /// 장 t 의 영역 → (그림, 높이, 폭, 그림이 덮는 원래 크기 영역). s 가 None 이면 원본. full = false 면 큰 원본은
    /// 빠른 미리보기(1/fast 크기)에서 잘라 옴 — 덮는 영역이 요청과 조금 다를 수 있어 같이 돌려줌.
    /// hdr = false: RGBA 8비트(일반 밝기로 바꾼 것) / true: RGBA 반정밀 실수, 화면용 P3 확장(sRGB 곡선, 1 = 보통 흰색)
    /// rough = 원래 크기로 보는 중 먼저 보일 대략 그림(빠른 크기) — 원래 크기 세션(큰 장)을 세워 둠. 아니면 빠른 크기로
    /// 돌아올 때 원래 크기 세션을 놓아 메모리를 돌려줌
    pub fn region(
        &mut self,
        s: Option<&Settings>,
        t: usize,
        rect: Rect,
        down: i32,
        hdr: bool,
        full: bool,
        rough: bool,
    ) -> Result<Region<Vec<u8>>> {
        let (px, h, w, covers) = self.region_pixels(s, t, rect, down, hdr, full, rough)?;
        match px {
            Pixels::Sdr(rgb) => {
                let mut rgba = Vec::with_capacity(h * w * 4);
                for p in rgb.chunks_exact(3) {
                    rgba.extend_from_slice(&[p[0], p[1], p[2], 255]);
                }
                Ok((rgba, h, w, covers))
            }
            Pixels::Linear(lin) => Ok((p3_extended_f16(&lin), h, w, covers)),
        }
    }

    /// region 의 HDR 을 AVIF(BT.2020 PQ) 파일 바이트로(원격 화면이 WebGPU 없이 <img> 로 HDR 을 띄울 때)
    pub fn region_avif(
        &mut self,
        s: Option<&Settings>,
        t: usize,
        rect: Rect,
        down: i32,
        full: bool,
        rough: bool,
    ) -> Result<Region<Vec<u8>>> {
        let (px, h, w, covers) = self.region_pixels(s, t, rect, down, true, full, rough)?;
        let Pixels::Linear(lin) = px else {
            return Err(vn::lang::tr("HDR 미리보기 값이 아닙니다", "Not HDR preview values").into());
        };
        Ok((crate::avif::encode(&lin, h, w)?, h, w, covers))
    }

    fn region_pixels(
        &mut self,
        s: Option<&Settings>,
        t: usize,
        rect: Rect,
        down: i32,
        hdr: bool,
        full: bool,
        rough: bool,
    ) -> Result<Region<Pixels>> {
        let n = self.n;
        if t >= n {
            return Err(vn::t!("장 번호가 범위 밖입니다: {t}", "Frame number out of range: {t}"));
        }
        let info = self.src.info();
        if !rect_fits(rect, down, info.width, info.height) {
            return Err(vn::t!(
                "미리보기 영역이 장 밖입니다: {rect:?} ÷{down}",
                "Preview area is outside the frame: {rect:?} ÷{down}"
            ));
        }
        self.use_scale(if full { 1 } else { self.fast })?;
        if !full && !rough {
            self.parked = self.parked.take().filter(|p| p.scale != 1);
        }
        let (rect, down) = self.scaled_rect(rect, down);
        if s.is_some() && self.sky_dirty {
            self.forget_results()?;
        }
        if let Some(s) = s {
            self.prepare(s, t)?;
        }
        // A·B 를 오가도 장을 다시 풀지 않게: 이 장에서 필요했던 가장 넓은 범위를 유지
        let (r, after) = s.map_or((0, 0), |s| (s.reach(), s.ahead()));
        self.want = if self.want.0 == t { (t, self.want.1.max(r), self.want.2.max(after)) } else { (t, r, after) };
        let (_, r, after) = self.want;
        self.ensure_frames((t as i32 - r).max(0), (t as i32 + after + 1).min(n as i32))?;
        let (px, h, w) = self.preview.region(s, t as i32, 0, n as i32, rect, down, hdr)?;
        let f = self.scale as i32;
        let covers = (rect.0 * f, rect.1 * f, rect.2 * f, rect.3 * f);
        Ok((px, h, w, covers))
    }

    /// 원래 크기 영역·줄임 → 지금 미리보기 크기 영역·줄임(줄임의 배수로 맞추고 장 안으로)
    fn scaled_rect(&self, (x, y, w, h): Rect, down: i32) -> (Rect, i32) {
        let f = self.scale as i32;
        if f == 1 {
            return ((x, y, w, h), down);
        }
        let info = self.src.info();
        let (fw, fh) = ((info.width / self.scale) as i32, (info.height / self.scale) as i32);
        let d = (down / f).max(1);
        let span = |a: i32, len: i32, max: i32| {
            let lo = (a / f / d * d).min(max - d).max(0);
            let hi = ((a + len + f - 1) / f).min(max);
            let n = ((hi - lo + d - 1) / d * d).max(d);
            (lo, if lo + n > max { n - d } else { n }.max(d))
        };
        let ((x, w), (y, h)) = (span(x, w, fw), span(y, h, fh));
        ((x, y, w, h), d)
    }

    /// 노이즈 기록: 장 t 의 자동 기록 + 네모로 맞춘 기록(네모가 있으면)
    /// 완성본에 쓰는 값이라 늘 원래 크기에서 잼
    pub fn profiles(&mut self, s: &Settings, t: usize, boxes: &[Rect]) -> Result<Value> {
        let n = self.ready_full(s, t)?;
        let (a, b) = self.preview.profiles(s, t as i32, 0, n as i32, boxes)?;
        let (nb, bins) = engine::profile_size();
        Ok(json!({"auto": a, "box": b, "nb": nb, "bins": bins}))
    }

    /// 자동 기록이 재는 곳(원래 크기 8×8 칸) — profiles 와 같은 겹친 장
    pub fn noise_spots(&mut self, s: &Settings, t: usize) -> Result<(Vec<u8>, usize, usize)> {
        let n = self.ready_full(s, t)?;
        self.preview.noise_spots(s, t as i32, 0, n as i32)
    }

    /// 노이즈 재기 준비: 원래 크기 미리보기에 장 t 를 설정 s 로 겹칠 분석·장을 넣음 → 장 수
    fn ready_full(&mut self, s: &Settings, t: usize) -> Result<usize> {
        let n = self.n;
        if t >= n {
            return Err(vn::t!("장 번호가 범위 밖입니다: {t}", "Frame number out of range: {t}"));
        }
        self.use_scale(1)?;
        self.prepare(s, t)?;
        self.ensure_frames((t as i32 - s.reach()).max(0), (t as i32 + s.ahead() + 1).min(n as i32))?;
        Ok(n)
    }

    /// 손으로 잰 기록을 미리보기에 고정(None = 자동). 빠른 미리보기(줄인 장)에선 안 씀
    pub fn fix_profiles(&mut self, data: Option<&[f64]>) -> Result<()> {
        self.fixed = data.map(<[f64]>::to_vec);
        if let Some(p) = self.parked.as_mut().filter(|p| p.scale == 1) {
            p.preview.fix_profiles(data)?;
        }
        self.preview.fix_profiles(if self.scale == 1 { data } else { None })
    }

    /// 그래프·겹쳐 보기 자료. 전체를 훑기 전엔 밝기 그래프·장면 줄 그림 없음(full = false)
    pub fn flicker_json(&self) -> Value {
        let f = &self.fl;
        let (means, g, ks) = match &self.full {
            Some(sc) => (&sc.means[..], &f.g[..], &sc.thumb_ks[..]),
            None => (&[][..], &[][..], &[][..]),
        };
        json!({"means": means, "g": g, "gy": f.grid.0, "gx": f.grid.1, "moves": self.moves,
               "has_sky": self.sky.is_some(), "sky_edited": self.sky_edit.is_some(), "thumb_ks": ks, "fast": self.fast, "full": self.full.is_some()})
    }

    /// 장 t 의 부분 깜빡임 칸 곱(gy·gx) — 지금 설정(A)의 깜빡임 손잡이로 잰 것
    pub fn cells_at(&self, t: usize) -> Vec<f64> {
        let c = self.fl.grid.0 * self.fl.grid.1;
        self.fl.cells.get(t * c..(t + 1) * c).map_or(Vec::new(), |v| v.to_vec())
    }

    pub fn grid(&self) -> (usize, usize) {
        self.fl.grid
    }
}
