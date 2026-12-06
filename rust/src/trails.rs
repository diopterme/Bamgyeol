//! 별 궤적(2장 답 1차, 4장 답: 한 장 사진 + 영상, 꼬리 길이 전부 / 최근 N장).
//! 장마다 가장 밝은 값을 남김(밝기 기준으로 그 장의 색까지 같이 — lab/stack.py trails 와 같은 규칙).
//! 완성본은 조각으로 따로 돌아 앞 조각의 궤적을 모름 → 노이즈를 지운 완성본을 처음부터 한 번 더 읽어 쌓음.
//! 최근 N장 = 지나간 궤적이 N장 동안 10% 로 서서히 어두워짐(장 N개를 다 들고 있지 않아도 됨).
use std::path::{Path, PathBuf};

use crate::as_le_bytes;
use crate::engine::{self, Image, Result};
use crate::lang::tr;
use crate::media::{self, MediaInfo};
use crate::photo::{self, OutSettings, Quality};

const TAIL_LEFT: f64 = 0.1; // 최근 N장: N장 지나면 이만큼 남음
const Y0: f32 = 64.0; // 10비트 좁은 범위 검은색·색 가운데
const C0: f32 = 512.0;

/// 궤적 상태(10비트 코드값 3평면). fade < 1 이면 넣기 전에 지난 궤적을 어둡게
struct Acc {
    codes: Vec<u16>,
    n: usize,
    fade: f32,
}

impl Acc {
    fn new(n: usize, tail: Option<usize>) -> Acc {
        let fade = tail.map_or(1.0, |t| TAIL_LEFT.powf(1.0 / t.max(1) as f64) as f32);
        Acc { codes: Vec::new(), n, fade }
    }

    fn add(&mut self, f: &[u16]) {
        if self.codes.is_empty() {
            self.codes = f.to_vec();
            return;
        }
        let n = self.n;
        let (y, c) = self.codes.split_at_mut(n);
        if self.fade < 1.0 {
            let d = self.fade;
            for v in y.iter_mut() {
                *v = (Y0 + (*v as f32 - Y0).max(0.0) * d).round() as u16;
            }
            for v in c.iter_mut() {
                *v = (C0 + (*v as f32 - C0) * d).round() as u16;
            }
        }
        for i in 0..n {
            if f[i] > y[i] {
                y[i] = f[i];
                c[i] = f[n + i];
                c[n + i] = f[2 * n + i];
            }
        }
    }
}

/// (Kr, Kb)
fn coeffs(matrix: &str) -> (f32, f32) {
    if matrix == "bt2020" {
        (0.2627, 0.0593)
    } else {
        (0.2126, 0.0722)
    }
}

/// 10비트 좁은 범위 Y·Cb·Cr 코드 → 인터리브 R'G'B'(0~1)
fn codes_to_rgb(codes: &[u16], n: usize, matrix: &str) -> Vec<f32> {
    let (kr, kb) = coeffs(matrix);
    let kg = 1.0 - kr - kb;
    let mut out = Vec::with_capacity(n * 3);
    for i in 0..n {
        let y = (codes[i] as f32 - Y0) / 876.0;
        let cb = (codes[n + i] as f32 - C0) / 896.0;
        let cr = (codes[2 * n + i] as f32 - C0) / 896.0;
        let r = y + 2.0 * (1.0 - kr) * cr;
        let b = y + 2.0 * (1.0 - kb) * cb;
        out.extend([r, (y - kr * r - kb * b) / kg, b]);
    }
    out
}

pub struct Made {
    pub video: Option<String>,
    pub still: String,
    pub preview: Option<String>,
}

/// 영상: 완성본 → <stem>_trails(.mov/.mp4) + 마지막 장(전부 쌓은 한 장, 16비트 TIFF) + 비교용 SDR 미리보기
pub fn from_video(
    final_path: &str,
    out: &str,
    stem: &str,
    target: Option<&str>,
    bits: Option<u32>,
    tail: Option<usize>,
    down: usize,
) -> Result<Made> {
    let info: MediaInfo = media::probe_video(final_path)?;
    let (vo, _) = media::video_output(&info, target, bits)?; // 완성본이 이미 저장 쪽 밝기·색 → 바꿀 것 없음
    let ext = vo.ext();
    let (vpath, spath, ppath) =
        (format!("{out}/{stem}_trails{ext}"), format!("{out}/{stem}_trails.tif"), format!("{out}/{stem}_trails_sdr.mp4"));
    let (vpart, ppart) = (format!("{out}/{stem}_trails.part{ext}"), format!("{out}/{stem}_trails_sdr.part.mp4"));
    let (w, h) = (info.width, info.height);
    let n = w * h;
    let mut writer = media::video_writer(&vpart, &info, &vo)?;
    let mut pv = media::preview_writer(&ppart, (w / down, h / down), &info.fps_str)?;
    let cs10 = media::code_scale(10, false);
    let mut tail_acc = Acc::new(n, tail);
    let mut all_acc = Acc::new(n, None);
    let shift = if info.bits == 8 { 2 } else { 0 }; // H.264 완성본(8비트) → 10비트 코드로
    media::read_codes(final_path, &info, 0, info.frames, None, |_, codes| {
        let c10: Vec<u16> = if shift == 0 { codes } else { codes.iter().map(|&v| v << shift).collect() };
        tail_acc.add(&c10);
        if tail.is_some() {
            all_acc.add(&c10);
        }
        writer.write(as_le_bytes(&tail_acc.codes))?;
        let im = Image::from_codes(&tail_acc.codes, h, w, &cs10)?;
        pv.write(&im.preview(&info.matrix, down)?)
    })?;
    writer.close()?;
    pv.close()?;
    let last = if tail.is_some() { &all_acc.codes } else { &tail_acc.codes };
    if last.is_empty() {
        return Err(tr("완성본에서 장을 못 읽었습니다", "Could not read frames from the final output").into());
    }
    let spart = format!("{out}/{stem}_trails.part.tif");
    write_still(&spart, last, (h, w), &info)?;
    for (a, b) in [(&vpart, &vpath), (&ppart, &ppath), (&spart, &spath)] {
        std::fs::rename(a, b).map_err(|e| crate::t!("궤적 파일 이름 바꾸기: {e}", "Renaming trails file: {e}"))?;
    }
    Ok(Made { video: Some(vpath), still: spath, preview: Some(ppath) })
}

/// 마지막 궤적 한 장(10비트 코드값)을 16비트 TIFF 로
fn write_still(path: &str, codes: &[u16], (h, w): (usize, usize), info: &MediaInfo) -> Result<()> {
    let rgb = codes_to_rgb(codes, h * w, &info.matrix);
    let os = OutSettings {
        target: "tiff".into(),
        primaries: info.primaries.clone(),
        transfer: info.transfer.clone(),
        bits: 16,
        q: Quality::from_settings(&engine::Settings::from_json(&serde_json::json!({}))?),
    }; // TIFF 라 화질 값은 안 씀
    photo::write_image(Path::new(path), &rgb, h, w, &os, (&info.transfer, &info.primaries), None, None, 0.0, 1)
}

const GRID: usize = 64; // 이어 주기: 하늘 움직임을 이 간격 점에서 재고 사이는 고르게
const BLOCK: usize = 64; // 별 고르기: 이 칸마다 바탕 밝기·흔들림
const STAR_SIGMA: f32 = 5.0; // 바탕 + 흔들림 × 이만큼보다 밝으면 별
const STAR_MIN: f32 = 0.02; // 그리고 바탕보다 적어도 이만큼(저장 값 0~1)
const MIN_STEP: f32 = 1.5; // 이보다 덜 움직인 별은 끊긴 데가 없음
const ARRIVE_LO: f32 = 0.5; // 다음 장 옮긴 자리 밝기(바탕 위) = 앞 장 별의 이 배 ~ ARRIVE_HI 배면 같은 별
const ARRIVE_HI: f32 = 2.0;

/// 쌓는 중인 궤적(R'G'B', 밝기)
struct Stack {
    rgb: Vec<f32>,
    luma: Vec<f32>,
    h: usize,
    w: usize,
}

impl Stack {
    fn new(h: usize, w: usize) -> Self {
        Stack { rgb: vec![0.0; h * w * 3], luma: vec![f32::MIN; h * w], h, w }
    }

    /// 한 장 전체를 밝은 쪽만 남기며 쌓음
    fn put_all(&mut self, luma: &[f32], rgb: &[f32], dims: (usize, usize)) -> Result<()> {
        if dims != (self.h, self.w) {
            return Err(tr("결과 사진 크기가 다릅니다", "Result photo sizes differ").into());
        }
        for (i, &l) in luma.iter().enumerate() {
            self.put(i, l, &rgb[i * 3..i * 3 + 3]);
        }
        Ok(())
    }

    fn put(&mut self, i: usize, l: f32, px: &[f32]) {
        if l > self.luma[i] {
            self.luma[i] = l;
            self.rgb[i * 3..i * 3 + 3].copy_from_slice(px);
        }
    }
}

/// 한 장: 엔진 장(하늘 맞추기용) + R'G'B' + 밝기 + 칸마다 (바탕, 별 문턱)
struct Frame {
    im: Image,
    rgb: Vec<f32>,
    luma: Vec<f32>,
    floor: Vec<(f32, f32)>,
}

impl Frame {
    /// (밝기, 바탕, 별 문턱)
    fn at(&self, x: usize, y: usize, w: usize) -> (f32, f32, f32) {
        let (bg, th) = self.floor[(y / BLOCK) * w.div_ceil(BLOCK) + x / BLOCK];
        (self.luma[y * w + x], bg, th)
    }
}

/// 칸마다 (바탕 = 가운데 값, 문턱 = 바탕 + 흔들림(1.4826 × 가운데 절대 차) × STAR_SIGMA)
fn star_floor(luma: &[f32], h: usize, w: usize) -> Vec<(f32, f32)> {
    let (by, bx) = (h.div_ceil(BLOCK), w.div_ceil(BLOCK));
    let mut out = vec![(0f32, 0f32); by * bx];
    let mut v = Vec::with_capacity(BLOCK * BLOCK);
    for j in 0..by {
        for i in 0..bx {
            v.clear();
            for y in j * BLOCK..((j + 1) * BLOCK).min(h) {
                v.extend_from_slice(&luma[y * w + i * BLOCK..y * w + ((i + 1) * BLOCK).min(w)]);
            }
            let mid = v.len() / 2;
            let bg = *v.select_nth_unstable_by(mid, f32::total_cmp).1;
            for x in v.iter_mut() {
                *x = (*x - bg).abs();
            }
            let mad = *v.select_nth_unstable_by(mid, f32::total_cmp).1;
            out[j * bx + i] = (bg, bg + (STAR_SIGMA * 1.4826 * mad).max(STAR_MIN));
        }
    }
    out
}

/// 사진 사이 빈 시간에 별이 지나간 길을 채움: 앞 장(a) 의 별 점마다 다음 장(b) 의 자리까지 1화소 걸음으로 앞 장 값을 찍음(밝은 쪽만).
/// 별인지는 "다음 장에서 그 자리는 바탕만큼 어두워졌고, 하늘 움직임만큼 옮긴 자리에 비슷한 밝기가 있음"으로 봄
/// → 땅 불빛(안 움직임)·땅 결(장마다 다른 자글거림)은 안 늘어남.
/// 하늘을 못 맞추면(별이 모자람) false
fn fill_gap(a: &Frame, b: &Frame, acc: &mut Stack) -> Result<bool> {
    let (h, w) = (acc.h, acc.w);
    let Some(field) = Shifts::measure(a, b, h, w)? else { return Ok(false) };
    // 하늘만: 두 장으로 만든 하늘 지도(엔진 skymap) — 칸 비교보다 지평선 근처 별까지 이음
    let sky = engine::sky_split(&a.im, &b.im, 1)?;
    for y in 0..h {
        for x in 0..w {
            if sky[y * w + x] < 0.5 {
                continue;
            }
            let Some((dx, dy, len)) = star_step(a, b, &field, x, y, h, w) else { continue };
            let i = y * w + x;
            let n = len.ceil() as usize;
            for k in 1..n {
                let t = k as f32 / n as f32;
                let (qx, qy) = ((x as f32 + dx * t).round() as usize, (y as f32 + dy * t).round() as usize);
                acc.put(qy * w + qx, a.luma[i], &a.rgb[i * 3..i * 3 + 3]);
            }
        }
    }
    Ok(true)
}

/// 앞 장 → 다음 장 하늘 움직임: GRID 칸 꼭짓점마다 잰 밀림, 사이는 네 점 가중
struct Shifts {
    d: Vec<(f32, f32)>,
    gy: usize,
    gx: usize,
}

impl Shifts {
    /// 하늘을 못 맞추면 None
    fn measure(a: &Frame, b: &Frame, h: usize, w: usize) -> Result<Option<Self>> {
        let (gy, gx) = (h.div_ceil(GRID) + 1, w.div_ceil(GRID) + 1);
        let xy: Vec<f64> = (0..gy).flat_map(|j| (0..gx).flat_map(move |i| [(i * GRID) as f64, (j * GRID) as f64])).collect();
        let Some(to) = engine::sky_map_points(&a.im, &b.im, 1, &xy)? else { return Ok(None) };
        let d = xy.chunks_exact(2).zip(to.chunks_exact(2)).map(|(p, q)| ((q[0] - p[0]) as f32, (q[1] - p[1]) as f32)).collect();
        Ok(Some(Shifts { d, gy, gx }))
    }

    fn at(&self, x: usize, y: usize) -> (f32, f32) {
        let (fx, fy) = (x as f32 / GRID as f32, y as f32 / GRID as f32);
        let (i0, j0) = (fx as usize, fy as usize);
        let (tx, ty) = (fx - i0 as f32, fy - j0 as f32);
        let at = |i: usize, j: usize| self.d[j.min(self.gy - 1) * self.gx + i.min(self.gx - 1)];
        let mix = |f: fn(&(f32, f32)) -> f32| {
            (1.0 - ty) * ((1.0 - tx) * f(&at(i0, j0)) + tx * f(&at(i0 + 1, j0)))
                + ty * ((1.0 - tx) * f(&at(i0, j0 + 1)) + tx * f(&at(i0 + 1, j0 + 1)))
        };
        (mix(|p| p.0), mix(|p| p.1))
    }
}

/// (x, y) 가 다음 장에서 옮겨 간 별이면 그 밀림(dx, dy, 길이), 아니면 None
fn star_step(a: &Frame, b: &Frame, field: &Shifts, x: usize, y: usize, h: usize, w: usize) -> Option<(f32, f32, f32)> {
    let (la, bga, tha) = a.at(x, y, w);
    if la <= tha {
        return None;
    }
    let ex = la - bga; // 바탕보다 밝은 만큼
    let (lb, bgb, _) = b.at(x, y, w);
    if lb > bgb + ARRIVE_LO * ex {
        return None; // 다음 장에서도 그 자리가 밝음 = 안 움직이는 것(또는 아직 덜 떠남)
    }
    let (dx, dy) = field.at(x, y);
    let len = dx.hypot(dy);
    let (cx, cy) = ((x as f32 + dx).round(), (y as f32 + dy).round());
    if len < MIN_STEP || cx < 1.0 || cy < 1.0 || cx as usize + 1 >= w || cy as usize + 1 >= h {
        return None;
    }
    // 옮긴 자리(반올림 어긋남 1화소 봐줌)에 비슷한 밝기 = 같은 별이 거기로 감
    let (cx, cy) = (cx as usize, cy as usize);
    let got = (cy - 1..=cy + 1)
        .flat_map(|j| (cx - 1..=cx + 1).map(move |i| (i, j)))
        .map(|(i, j)| b.at(i, j, w))
        .map(|(l, bg, _)| l - bg)
        .fold(f32::MIN, f32::max);
    if got < ARRIVE_LO * ex || got > ARRIVE_HI * ex {
        return None;
    }
    Some((dx, dy, len))
}

/// 사진 묶음: 결과 사진들(frames/) → 전부 쌓은 한 장(결과와 같은 형식) <out>/<stem>_trails<ext>.
/// gap = 사진 사이 끊긴 점선을 이어 줌(별만, 땅은 그대로)
pub fn from_photos(
    frames_dir: &str,
    out: &str,
    stem: &str,
    os: &OutSettings,
    src_info: &MediaInfo,
    exif_from: Option<&Path>,
    gap: bool,
) -> Result<Made> {
    let files: Vec<PathBuf> = photo::list_photos(frames_dir)?;
    let k = coeffs(&src_info.matrix);
    let mut best: Option<Stack> = None;
    let mut prev: Option<Frame> = None;
    let mut missed = 0;
    for f in &files {
        let img = photo::read_image(f)?;
        let luma = luma_of(&img.data, k);
        let acc = best.get_or_insert_with(|| Stack::new(img.h, img.w));
        acc.put_all(&luma, &img.data, (img.h, img.w))?;
        if gap {
            let cur = Frame {
                im: Image::from_rgb(&img.data, img.h, img.w, 0, &src_info.matrix)?,
                floor: star_floor(&luma, img.h, img.w),
                rgb: img.data,
                luma,
            };
            if let Some(p) = &prev {
                if !fill_gap(p, &cur, acc)? {
                    missed += 1;
                }
            }
            prev = Some(cur);
        }
    }
    if missed > 0 {
        eprintln!(
            "{}",
            crate::t!(
                "별 궤적 이어 주기: 하늘을 못 맞춘 사진 사이 {missed}곳은 그대로 둠",
                "Joining star trails: left {missed} gaps where the sky could not be aligned"
            )
        );
    }
    let Stack { rgb, h, w, .. } = best.ok_or(tr("결과 사진이 없습니다", "No result photos"))?;
    let ext = photo::out_ext(&os.target);
    let (path, part) = (format!("{out}/{stem}_trails{ext}"), format!("{out}/{stem}_trails.part{ext}"));
    // 결과 사진은 이미 저장 쪽 밝기·색 → 그대로
    photo::write_image(Path::new(&part), &rgb, h, w, os, (&os.transfer, &os.primaries), src_info.peak, exif_from, 0.0, 1)?;
    std::fs::rename(&part, &path).map_err(|e| crate::t!("궤적 사진 이름 바꾸기: {e}", "Renaming trails photo: {e}"))?;
    Ok(Made { video: None, still: path, preview: None })
}

/// 한 장의 밝기(행렬 계수 kr·kb)
fn luma_of(rgb: &[f32], (kr, kb): (f32, f32)) -> Vec<f32> {
    rgb.chunks_exact(3).map(|p| kr * p[0] + (1.0 - kr - kb) * p[1] + kb * p[2]).collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn brightest_wins_and_fades() {
        // 2점: 첫 장은 0번 점이 밝고, 둘째 장은 1번 점이 밝음 → 전부 = 둘 다 밝은 쪽, 색도 같이
        let f1 = [900, 100, 600, 512, 700, 512];
        let f2 = [100, 800, 512, 400, 512, 300];
        let mut a = Acc::new(2, None);
        a.add(&f1);
        a.add(&f2);
        assert_eq!(a.codes, vec![900, 800, 600, 400, 700, 300]);
        // 꼬리 1장: 한 장 지나면 10% 로 → 0번 점은 64 + 836·0.1
        let mut t = Acc::new(2, Some(1));
        t.add(&f1);
        t.add(&f2);
        assert_eq!(t.codes[0], (64.0f32 + 836.0 * 0.1).round() as u16);
        assert_eq!(t.codes[1], 800);
    }

    #[test]
    fn gray_codes_stay_gray() {
        let rgb = codes_to_rgb(&[64 + 438, 512, 512], 1, "bt2020");
        assert!(rgb.iter().all(|&v| (v - 0.5).abs() < 1e-3), "{rgb:?}");
    }
}
