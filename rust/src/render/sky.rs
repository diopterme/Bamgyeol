//! 하늘 지도 찾기(자동 칠)와 손으로 고친 하늘 본 격자
use std::collections::BTreeSet;

use crate::engine::{self, Image, Result};
use crate::lang::tr;
use crate::media::MediaInfo;
use crate::source::Source;

const SKY_SPAN: i64 = 7; // 하늘 지도: 기준 장 앞뒤 이만큼
const MASK_REACH: i64 = 7; // pipeline.MASK_REACH: 하늘 지도가 쓰는 장 거리
const SKY_EDIT_WIDTH: f64 = 2048.0; // 손으로 고친 하늘 본은 폭이 이 언저리인 격자로(큰 원본도 파일이 작게)

/// 하늘 지도(기준 장 sky_frame, [start, start+t) 안쪽으로) + 카메라가 움직이는 영상인가
pub fn sky_map(src: &Source, start: usize, t: usize, sky_frame: usize) -> Result<(Vec<f32>, bool)> {
    sky_map_until(src, start, t, sky_frame, &|| false)
}

/// 하늘 지도 기준 장: 짧은 구간(15장 미만)이면 구간 안쪽으로
fn sky_ref(start: usize, t: usize, sky_frame: usize) -> i64 {
    (start as i64 + (sky_frame as i64 - start as i64).max(SKY_SPAN).min(t as i64 - 1 - SKY_SPAN))
        .clamp(start as i64, (start + t) as i64 - 1)
}

/// sky_map 과 같고 stop() 이 참이면 남은 장을 안 풀고 그만둠(앱 열기 그만두기: 큰 사진 몇 장 풀기도 오래 걸림)
pub fn sky_map_until(
    src: &Source,
    start: usize,
    t: usize,
    sky_frame: usize,
    stop: &dyn Fn() -> bool,
) -> Result<(Vec<f32>, bool)> {
    let info = src.info();
    let r = sky_ref(start, t, sky_frame);
    let lo = sky_lo(info, r - SKY_SPAN);
    let frames = sky_frames(src, lo, r - lo, &[-1, 1], stop)?;
    if stop() {
        return Err("그만둠".into());
    }
    let sky = engine::find_sky(&frames, (r - lo) as usize, info.height, info.width)?;
    Ok((sky, camera_moves(&frames, (r - lo) as usize)?))
}

/// 처음 자동 칠: 3/4 → 1/4 → 1/2 지점 지도 중 상식 검사를 처음 통과한 것. 밤→새벽 영상은 3/4 지점이 낮 장이라 지도가 깨짐.
/// 고른 지도가 다른 지점 지도 하나와라도 90% 넘게 같으면 그대로, 아니면 세 장 다수결. 셋 다 깨지면 3/4 그대로.
pub fn auto_sky_map_until(src: &Source, start: usize, t: usize, stop: &dyn Fn() -> bool) -> Result<(Vec<f32>, bool)> {
    let n = src.info().frames;
    let pos = [n * 3 / 4, n / 4, n / 2];
    let w = src.info().width;
    let mut maps: Vec<(Vec<f32>, bool)> = Vec::new();
    // 짧은 구간은 세 지점이 같은 기준 장으로 조여짐 → 같은 장이면 앞 지도 그대로(원래 크기 다섯 장 다시 풀지 않음)
    let refs: Vec<i64> = pos.iter().map(|&p| sky_ref(start, t, p)).collect();
    let map_at = |k: usize, maps: &[(Vec<f32>, bool)]| -> Result<(Vec<f32>, bool)> {
        match (0..maps.len()).find(|&j| refs[j] == refs[k]) {
            Some(j) => Ok(maps[j].clone()),
            None => sky_map_until(src, start, t, pos[k], stop),
        }
    };
    let mut pick = None;
    for k in 0..pos.len() {
        let m = map_at(k, &maps)?;
        maps.push(m);
        if sky_sane(&maps.last().unwrap().0, w) {
            pick = Some(maps.len() - 1);
            break;
        }
    }
    let Some(pick) = pick else {
        return Ok(maps.swap_remove(0));
    };
    for k in 0..3 {
        if k == pick {
            continue;
        }
        if k >= maps.len() {
            let m = map_at(k, &maps)?;
            maps.push(m);
        }
        if same_share(&maps[pick].0, &maps[k].0) >= SKY_AGREE {
            println!("{}", crate::t!("analyze: 하늘 지도 {} 지점", "analyze: sky mask at {}", ["3/4", "1/4", "1/2"][pick]));
            return Ok(maps.swap_remove(pick));
        }
    }
    // 가운데값 ≥ 0.5 = 둘 이상이 하늘(다수결), 경계는 그 지도의 부드러운 값 그대로
    println!("{}", tr("analyze: 하늘 지도 세 지점 다수결", "analyze: sky mask by majority of three points"));
    let follow = maps[pick].1;
    let v = (0..maps[0].0.len())
        .map(|i| {
            let (a, b, c) = (maps[0].0[i], maps[1].0[i], maps[2].0[i]);
            a.min(b).max(a.max(b).min(c))
        })
        .collect();
    Ok((v, follow))
}

const SKY_AGREE: f64 = 0.9;

/// 맨 위 10% 줄은 거의 하늘(80% 넘게)이고 전체는 5~95% 하늘
fn sky_sane(m: &[f32], w: usize) -> bool {
    let share = |v: &[f32]| v.iter().filter(|&&x| x >= 0.5).count() as f64 / v.len().max(1) as f64;
    let top = &m[..(m.len() / w / 10).max(1) * w];
    let all = share(m);
    share(top) >= 0.8 && (0.05..=0.95).contains(&all)
}

/// 두 지도에서 하늘·땅이 같은 화소 비율
fn same_share(a: &[f32], b: &[f32]) -> f64 {
    a.iter().zip(b).filter(|(x, y)| (**x >= 0.5) == (**y >= 0.5)).count() as f64 / a.len().max(1) as f64
}

/// 하늘 지도용 장 묶음 크기: 2·SKY_SPAN+1 장(원본이 더 짧으면 원본 전부)
fn sky_count(info: &MediaInfo) -> i64 {
    (2 * SKY_SPAN + 1).min(info.frames as i64)
}

/// 하늘 지도용 장 묶음 중 쓰는 장(가운데·앞뒤 MASK_REACH·mid+extra)만 들고 나머지는 None
fn sky_frames(src: &Source, lo: i64, mid: i64, extra: &[i64], stop: &dyn Fn() -> bool) -> Result<Vec<Option<Image>>> {
    let n = sky_count(src.info());
    let keep: BTreeSet<i64> =
        [mid].into_iter().chain([-MASK_REACH, MASK_REACH].iter().chain(extra).map(|d| (mid + d).clamp(0, n - 1))).collect();
    let lo =
        usize::try_from(lo).map_err(|_| tr("하늘 지도를 만들 장이 모자랍니다", "Not enough frames to build the sky mask"))?;
    src.images(lo, n as usize, &|j| !stop() && keep.contains(&(j as i64)))
}

/// 가운데 장과 바로 앞·뒤 장 둘 다에서 땅 밀림이 보이면 = 카메라가 움직이는 영상
fn camera_moves(frames: &[Option<Image>], mid: usize) -> Result<bool> {
    let get = |j: usize| {
        frames.get(j).and_then(|f| f.as_ref()).ok_or(tr("하늘 지도용 장이 모자랍니다", "Not enough frames for the sky mask"))
    };
    if mid == 0 || mid + 1 >= frames.len() {
        return Ok(false); // 앞뒤 장이 없으면 모름 = 안 움직이는 것으로
    }
    for j in [mid - 1, mid + 1] {
        if !engine::ground_moves(get(mid)?, get(j)?, j as i32 - mid as i32)? {
            return Ok(false);
        }
    }
    Ok(true)
}

/// 하늘 지도용 장 묶음의 첫 장을 원본 안으로(짧은 구간에서 0 앞·끝 뒤로 나가지 않게)
fn sky_lo(info: &MediaInfo, lo: i64) -> i64 {
    lo.clamp(0, (info.frames as i64 - sky_count(info)).max(0))
}

/// 손으로 고친 하늘 본 격자: 원래 크기의 몇 분의 1(k×k 화소가 한 칸)
pub fn sky_edit_step(width: usize) -> usize {
    ((width as f64 / SKY_EDIT_WIDTH).round() as usize).max(1)
}

/// 하늘 지도(원래 크기) → 고친 본 격자(k×k 평균) → (값, 높이, 폭)
pub fn sky_shrink(v: &[f32], h: usize, w: usize) -> (Vec<f32>, usize, usize) {
    let k = sky_edit_step(w);
    let (sh, sw) = (h / k, w / k);
    let mut out = vec![0.0f32; sh * sw];
    for y in 0..sh * k {
        for x in 0..sw * k {
            out[y / k * sw + x / k] += v[y * w + x];
        }
    }
    let area = (k * k) as f32;
    (out.into_iter().map(|s| s / area).collect(), sh, sw)
}

/// 고친 본 격자 → 원래 크기(쌍선형, 화소 가운데 맞춤 — lab/skymap.py grow 와 같은 방식)
pub fn sky_grow(small: &[f32], sh: usize, sw: usize, h: usize, w: usize) -> Vec<f32> {
    let k = sky_edit_step(w) as f64;
    let axis = |n: usize, m: usize| -> Vec<(usize, usize, f32)> {
        (0..n)
            .map(|i| {
                let s = ((i as f64 + 0.5) / k - 0.5).clamp(0.0, (m - 1) as f64);
                let i0 = s.floor() as usize;
                (i0, (i0 + 1).min(m - 1), (s - i0 as f64) as f32)
            })
            .collect()
    };
    let (ys, xs) = (axis(h, sh), axis(w, sw));
    let mut out = Vec::with_capacity(h * w);
    for &(y0, y1, fy) in &ys {
        let (r0, r1) = (&small[y0 * sw..(y0 + 1) * sw], &small[y1 * sw..(y1 + 1) * sw]);
        for &(x0, x1, fx) in &xs {
            let top = r0[x0] * (1.0 - fx) + r0[x1] * fx;
            let bot = r1[x0] * (1.0 - fx) + r1[x1] * fx;
            out.push(top * (1.0 - fy) + bot * fy);
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    /// 고친 하늘 본: 9.5K 폭은 5칸 격자, 줄였다 키우면 위 하늘·아래 땅이 그대로(경계 둘레 한 칸만 섞임)
    #[test]
    fn sky_edit_roundtrip() {
        let (h, w) = (6336, 9504);
        assert_eq!(sky_edit_step(w), 5);
        assert_eq!(sky_edit_step(3840), 2);
        let full: Vec<f32> = (0..h * w).map(|i| if i / w < 3000 { 1.0 } else { 0.0 }).collect();
        let (small, sh, sw) = sky_shrink(&full, h, w);
        assert_eq!((sh, sw), (h / 5, w / 5));
        let back = sky_grow(&small, sh, sw, h, w);
        assert_eq!(back.len(), h * w);
        let row = |y: usize| back[y * w + w / 2];
        assert_eq!((row(0), row(2990), row(3010), row(h - 1)), (1.0, 1.0, 0.0, 0.0));
    }
}
