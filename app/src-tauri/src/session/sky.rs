//! 준비 탭 하늘 본: 붓으로 고치기·다시 찾기·되돌리기, 잰 하늘 움직임
use serde_json::{json, Value};
use vn::engine::Result;

use super::Session;

const SKY_UNDO: usize = 20;

/// 되돌릴 하늘 본: 자동으로 찾은 것(원래 크기, 반정밀 — 지도가 원래 반정밀이라 그대로) / 손으로 고친 격자
pub(super) enum SkyState {
    Auto(Vec<half::f16>),
    Edit(Vec<f32>, usize, usize),
}

/// 렌더는 하늘 지도를 반정밀도로 보관해 씀(render.rs analyze) → 미리보기도 같은 값으로
pub(super) fn as_half(v: Vec<f32>) -> Vec<f32> {
    v.into_iter().map(|x| half::f16::from_f32(x).to_f32()).collect()
}

impl Session {
    /// 하늘 본을 손으로 칠함. 붓 = [x, y, 반지름(원래 크기 화소), 1 = 하늘 / 0 = 땅] — 격자에 칠하고 키워 씀
    pub fn sky_paint(&mut self, dabs: &[[f64; 4]]) -> Result<()> {
        self.sky_mark();
        let info = self.src.info();
        let (h, w) = (info.height, info.width);
        let sky = self.sky.as_ref().ok_or(vn::lang::tr("하늘 지도가 없습니다", "No sky mask"))?;
        let (mut small, sh, sw) = self.sky_edit.take().unwrap_or_else(|| vn::render::sky_shrink(sky, h, w));
        let k = vn::render::sky_edit_step(w) as f64;
        for &[x, y, r, v] in dabs {
            // 격자 칸 가운데 = 원래 크기 ((i + 0.5)·k)
            let (cx, cy, rr) = (x / k - 0.5, y / k - 0.5, (r / k).max(0.5));
            let (y0, y1) = ((cy - rr).ceil().max(0.0) as usize, ((cy + rr).floor().max(-1.0) + 1.0).min(sh as f64) as usize);
            let (x0, x1) = ((cx - rr).ceil().max(0.0) as usize, ((cx + rr).floor().max(-1.0) + 1.0).min(sw as f64) as usize);
            for gy in y0..y1 {
                for gx in x0..x1 {
                    if (gx as f64 - cx).powi(2) + (gy as f64 - cy).powi(2) <= rr * rr {
                        small[gy * sw + gx] = v.clamp(0.0, 1.0) as f32;
                    }
                }
            }
        }
        self.set_edit(small, sh, sw);
        Ok(())
    }

    fn set_edit(&mut self, small: Vec<f32>, sh: usize, sw: usize) {
        let info = self.src.info();
        self.sky = Some(as_half(vn::render::sky_grow(&small, sh, sw, info.height, info.width)));
        self.sky_edit = Some((small, sh, sw));
        self.sky_dirty = true;
    }

    /// 새로 찾은 하늘 지도로 바꿈: edited = 이 장으로 다시 찾음(완성본에도 이 본을 넘김) / 아니면 처음대로(렌더가 같은 것을 찾음)
    pub fn set_sky(&mut self, sky: Vec<f32>, edited: bool) -> Result<()> {
        let info = self.src.info();
        if sky.len() != info.height * info.width {
            return Err(vn::lang::tr("하늘 지도 크기가 원본과 다릅니다", "The sky mask size differs from the source").into());
        }
        let (h, w) = (info.height, info.width);
        self.sky_mark();
        if edited {
            let (small, sh, sw) = vn::render::sky_shrink(&sky, h, w);
            self.set_edit(small, sh, sw);
        } else {
            self.sky = Some(as_half(sky));
            self.sky_edit = None;
            self.sky_dirty = true;
        }
        Ok(())
    }

    fn sky_state(&self) -> Option<SkyState> {
        match &self.sky_edit {
            Some((v, h, w)) => Some(SkyState::Edit(v.clone(), *h, *w)),
            None => self.sky.as_ref().map(|v| SkyState::Auto(v.iter().map(|&x| half::f16::from_f32(x)).collect())),
        }
    }

    fn put_sky(&mut self, st: SkyState) {
        match st {
            SkyState::Auto(v) => {
                self.sky = Some(v.into_iter().map(f32::from).collect());
                self.sky_edit = None;
                self.sky_dirty = true;
            }
            SkyState::Edit(v, h, w) => self.set_edit(v, h, w),
        }
    }

    /// 바꾸기 전 본을 되돌리기에 쌓음(다시 하기는 버림)
    fn sky_mark(&mut self) {
        if let Some(st) = self.sky_state() {
            if self.sky_undo.len() == SKY_UNDO {
                self.sky_undo.remove(0);
            }
            self.sky_undo.push(st);
            self.sky_redo.clear();
        }
    }

    /// 되돌리기(redo = 다시 하기). 쌓인 게 없으면 그대로
    pub fn sky_step(&mut self, redo: bool) -> Result<()> {
        let st = if redo { self.sky_redo.pop() } else { self.sky_undo.pop() };
        let Some(st) = st else { return Ok(()) };
        let now = self.sky_state().ok_or(vn::lang::tr("하늘 지도가 없습니다", "No sky mask"))?;
        if redo {
            self.sky_undo.push(now)
        } else {
            self.sky_redo.push(now)
        }
        self.put_sky(st);
        Ok(())
    }

    /// 화면용: 고쳤나, 되돌리기·다시 하기 남은 수, 하늘 움직임을 잰 장(없으면 null)
    pub fn sky_hist(&self) -> Value {
        json!({"edited": self.sky_edit.is_some(), "undo": self.sky_undo.len(), "redo": self.sky_redo.len(),
               "motion_t": self.sky_motion.as_ref().map(|(_, t)| *t)})
    }

    /// 지금 하늘 지도(원래 크기, 하늘 움직임 재기용)
    pub fn sky_full(&self) -> Option<Vec<f32>> {
        self.sky.clone()
    }

    /// 잰 하늘 움직임을 씀(None = 없앰) — 기억한 결과는 버림
    pub fn set_sky_motion(&mut self, m: Option<(Vec<f64>, usize)>) {
        self.sky_motion = m;
        self.sky_dirty = true;
    }

    /// 완성본에 넘길 잰 하늘 움직임
    pub fn sky_motion(&self) -> Option<&[f64]> {
        self.sky_motion.as_ref().map(|(v, _)| &v[..])
    }

    /// 완성본에 넘길 고친 하늘 본 격자(고치지 않았으면 None)
    /// 제자리 물체(원래 크기 0/1)
    pub fn steady_full(&self) -> Option<&[u8]> {
        self.steady.as_deref()
    }

    pub fn sky_edit(&self) -> Option<(&[f32], usize, usize)> {
        self.sky_edit.as_ref().map(|(v, h, w)| (&v[..], *h, *w))
    }

    /// 하늘 지도를 폭 w 언저리로 줄인 것(0~255) → (값, 높이, 폭)
    pub fn sky_small(&self, w: usize) -> Option<(Vec<u8>, usize, usize)> {
        let sky = self.sky.as_ref()?;
        let info = self.src.info();
        let step = (info.width / w.max(1)).max(1);
        let (oh, ow) = (info.height / step, info.width / step);
        let mut out = Vec::with_capacity(oh * ow);
        for y in 0..oh {
            for x in 0..ow {
                let v = sky[y * step * info.width + x * step];
                out.push((v.clamp(0.0, 1.0) * 255.0) as u8);
            }
        }
        Some((out, oh, ow))
    }
}
