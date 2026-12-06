//! 준비 탭 하늘 명령: 하늘 지도 보기·붓질·되돌리기·다시 찾기·하늘 움직임 재기, 작업에 넘길 파일
use serde_json::{json, Value};
use vn::engine;
use vn::source::Source;

use super::with_session;
use crate::util::{framed, hash_with, write_atomic, write_bytes};
use crate::{App, Ctx, Res};

/// 하늘 지도(줄인 것): 앞 8바이트 = 높이·폭, 뒤 = 0~255
pub fn sky_overlay(st: &Ctx, w: usize) -> Res<Vec<u8>> {
    with_session(st, |s| {
        let (v, oh, ow) = s.sky_small(w).ok_or(vn::lang::tr("하늘 지도가 없습니다", "No sky mask"))?;
        Ok(framed(&[oh, ow], &v))
    })
}

/// 준비 탭 붓: 하늘 본을 칠함(dabs = [x, y, 반지름, 1 하늘 / 0 땅], 원래 크기 화소)
pub fn sky_paint(st: &Ctx, dabs: Vec<[f64; 4]>) -> Res<Value> {
    with_session(st, |s| {
        s.sky_paint(&dabs)?;
        Ok(s.sky_hist())
    })
}

/// 하늘 본 되돌리기(redo = 다시 하기) → 고쳤나·남은 수
pub fn sky_undo(st: &Ctx, redo: bool) -> Res<Value> {
    with_session(st, |s| {
        s.sky_step(redo)?;
        Ok(s.sky_hist())
    })
}

/// 하늘 본 다시 찾기: t = 이 장으로(고친 본이 됨) / None = 처음대로(렌더와 같은 처음 자동 칠). 큰 사진은 몇 초 걸려 세션을 잡지 않고 찾음
pub fn sky_find(st: &Ctx, t: Option<usize>) -> Res<Value> {
    let (path, n) = with_session(st, |s| Ok((s.path.clone(), s.n)))?;
    let src = Source::open(&path)?;
    let (sky, _) = match t {
        Some(t) => vn::render::sky_map(&src, 0, n, t.min(n - 1))?,
        None => vn::render::auto_sky_map_until(&src, 0, n, &|| false)?,
    };
    with_session(st, |s| {
        if s.path != path {
            Err(vn::lang::tr("그새 다른 원본을 열었습니다", "Another source was opened in the meantime").into())
        } else {
            s.set_sky(sky, t.is_some())?;
            Ok(s.sky_hist())
        }
    })
}

/// 하늘 움직임 재기(설정 sky_hold): 장 t 와 앞뒤 3장을 원래 크기로 풀어 잼. 9.5K 사진 7장 몇 초 — 세션을 잡지 않고 잼
pub fn sky_motion(st: &Ctx, t: usize) -> Res<Value> {
    let (path, n, sky) = with_session(st, |s| {
        Ok((s.path.clone(), s.n, s.sky_full().ok_or(vn::lang::tr("하늘 지도가 없습니다", "No sky mask"))?))
    })?;
    let src = Source::open(&path)?;
    let t = t.min(n - 1);
    let (lo, hi) = (t.saturating_sub(3), (t + 4).min(n));
    let frames: Vec<engine::Image> = src
        .images(lo, hi - lo, &|_| true)?
        .into_iter()
        .map(|f| f.ok_or_else(|| vn::lang::tr("장을 못 읽었습니다", "Couldn't read the frame").to_string()))
        .collect::<Result<_, _>>()?;
    let got = engine::measure_sky(&frames, t - lo, &sky, None)?;
    with_session(st, |s| {
        if s.path != path {
            return Err(vn::lang::tr("그새 다른 원본을 열었습니다", "Another source was opened in the meantime").into());
        }
        let ok = got.is_some();
        if ok {
            s.set_sky_motion(got.map(|v| (v, t)));
        }
        let mut h = s.sky_hist();
        h["measured"] = json!(ok);
        Ok(h)
    })
}

/// 잰 하늘 움직임 → 앱 자료 폴더 sky/motion_<값 해시>.json(작업마다 그때 값을 쓰게 값으로 이름)
pub fn save_sky_motion(st: &App, v: &[f64]) -> Res<String> {
    use std::hash::Hash;
    let dir = st.data.join("sky");
    std::fs::create_dir_all(&dir).map_err(|e| format!("{}: {e}", dir.display()))?;
    let hash = hash_with(|h| v.iter().for_each(|x| x.to_bits().hash(h)));
    let file = dir.join(format!("motion_{hash:016x}.json"));
    if !file.is_file() {
        write_bytes(&file, json!({"v": v}).to_string().as_bytes())?;
    }
    Ok(file.display().to_string())
}

/// 제자리 물체(원래 크기 0/1) → 앱 자료 폴더 sky/steady_<값 해시>.npy
pub fn save_steady(st: &App, (v, h, w): (&[u8], usize, usize)) -> Res<String> {
    use std::hash::Hash;
    let dir = st.data.join("sky");
    std::fs::create_dir_all(&dir).map_err(|e| format!("{}: {e}", dir.display()))?;
    let hash = hash_with(|hs| (h, w, v).hash(hs));
    let file = dir.join(format!("steady_{hash:016x}.npy"));
    if !file.is_file() {
        write_atomic(&file, |p| vn::npy::write(&p.display().to_string(), &[h, w], v))?;
    }
    Ok(file.display().to_string())
}

/// 고친 하늘 본 → 앱 자료 폴더 sky/sky_<값 해시>.npy(반정밀, 격자 크기). 작업마다 그때 본을 쓰게 값으로 이름(같은 본은 한 파일)
pub fn save_sky(st: &App, (v, h, w): (&[f32], usize, usize)) -> Res<String> {
    use std::hash::Hash;
    let dir = st.data.join("sky");
    std::fs::create_dir_all(&dir).map_err(|e| format!("{}: {e}", dir.display()))?;
    let half: Vec<half::f16> = v.iter().map(|&x| half::f16::from_f32(x)).collect();
    let hash = hash_with(|hs| {
        (h, w).hash(hs);
        half.iter().for_each(|x| x.to_bits().hash(hs));
    });
    let file = dir.join(format!("sky_{hash:016x}.npy"));
    if !file.is_file() {
        write_atomic(&file, |p| vn::npy::write(&p.display().to_string(), &[h, w], &half))?;
    }
    Ok(file.display().to_string())
}
