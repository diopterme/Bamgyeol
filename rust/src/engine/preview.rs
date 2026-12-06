//! 미리보기 세션(cpp/src/preview.h)
use std::ffi::c_int;
use std::ptr;

use super::{check, cstr, ffi, last_error, profile_len, Image, Result, Settings, SKY_MOTION_LEN};
use crate::lang::tr;

pub struct PreviewSetup<'a> {
    pub transfer: &'a str,
    pub matrix: &'a str,
    pub start: i32,
    pub g: &'a [f64],
    pub cells: Option<(&'a [f64], usize)>, // (t·칸, 칸 수)
    pub sky: Option<(&'a [f32], usize, usize)>,
    pub sky_key: Option<i32>, // 카메라가 움직이면 보는 장(지도는 조각 첫 장 것을 sky_drift 만큼 옮겨 씀)
    pub sky_drift: (f64, f64),
}

/// 화면용 그림: SDR 8비트 RGB 또는 선형 RGB(BT.2020, 1 = 보통 흰색 203nit)
pub enum Pixels {
    Sdr(Vec<u8>),
    Linear(Vec<f32>),
}

/// 미리보기 세션(cpp/src/preview.h): 앞뒤 원본 장을 넣어 두고 영역만 화면용 그림으로.
pub struct Preview(*mut ffi::Opaque);
unsafe impl Send for Preview {}

impl Preview {
    pub fn new(su: &PreviewSetup) -> Result<Self> {
        let (cells, cells_c) = su.cells.map_or((ptr::null(), 0), |(c, n)| (c.as_ptr(), n as c_int));
        let (sky, sh, sw) = su.sky.map_or((ptr::null(), 0, 0), |(p, h, w)| (p.as_ptr(), h as c_int, w as c_int));
        let p = unsafe {
            ffi::vn_preview_new(
                cstr(su.transfer)?.as_ptr(),
                cstr(su.matrix)?.as_ptr(),
                su.start,
                su.g.as_ptr(),
                su.g.len() as c_int,
                cells,
                cells_c,
                sky,
                sh,
                sw,
                su.sky_key.unwrap_or(-1),
            )
        };
        if p.is_null() {
            Err(last_error())
        } else {
            Ok(Preview(p))
        }
    }

    /// 원본 장 k(엔진이 가져감 — 큰 장 두 벌을 같이 들지 않게)
    pub fn add(&mut self, k: i32, im: Image) -> Result<()> {
        check(unsafe { ffi::vn_preview_add(self.0, k, im.0) })
    }

    /// [lo, hi) 밖 장은 놓음
    pub fn keep(&mut self, lo: i32, hi: i32) -> Result<()> {
        check(unsafe { ffi::vn_preview_keep(self.0, lo, hi) })
    }

    /// 깜빡임 곱·하늘 지도만 바꿈(넣어 둔 장·기억한 결과는 그대로). su 의 transfer·matrix·start 는 안 씀.
    pub fn set_analysis(&mut self, su: &PreviewSetup) -> Result<()> {
        let (cells, cells_c) = su.cells.map_or((ptr::null(), 0), |(c, n)| (c.as_ptr(), n as c_int));
        let (sky, sh, sw) = su.sky.map_or((ptr::null(), 0, 0), |(p, h, w)| (p.as_ptr(), h as c_int, w as c_int));
        check(unsafe {
            ffi::vn_preview_analysis(
                self.0,
                su.g.as_ptr(),
                su.g.len() as c_int,
                cells,
                cells_c,
                sky,
                sh,
                sw,
                su.sky_key.unwrap_or(-1),
                su.sky_drift.0,
                su.sky_drift.1,
            )
        })
    }

    /// 장 t 결과(s 가 None 이면 원본)의 영역 (x, y, w, h) 를 1/down 으로 → (그림, 높이, 폭).
    /// 앞뒤 장 [lo, hi) 는 렌더처럼 원본 끝에서 잘린 범위.
    #[allow(clippy::too_many_arguments)]
    pub fn region(
        &mut self,
        s: Option<&Settings>,
        t: i32,
        lo: i32,
        hi: i32,
        (x, y, w, h): (i32, i32, i32, i32),
        down: i32,
        linear: bool,
    ) -> Result<(Pixels, usize, usize)> {
        if down < 1 || w < down || h < down {
            return Err(
                tr("미리보기 영역이 너무 작거나 down 이 잘못됐습니다", "Preview area is too small or down is invalid").into()
            );
        }
        let n = (h / down) as usize * (w / down) as usize * 3;
        let mut px = if linear { Pixels::Linear(vec![0f32; n]) } else { Pixels::Sdr(vec![0u8; n]) };
        let (sdr, lin) = match &mut px {
            Pixels::Sdr(v) => (v.as_mut_ptr(), ptr::null_mut()),
            Pixels::Linear(v) => (ptr::null_mut(), v.as_mut_ptr()),
        };
        let (mut oh, mut ow) = (0, 0);
        check(unsafe {
            ffi::vn_preview_region(
                self.0,
                s.map_or(ptr::null(), |s| s.0 as *const _),
                t,
                lo,
                hi,
                x,
                y,
                w,
                h,
                down,
                s.is_none() as c_int,
                sdr,
                lin,
                &mut oh,
                &mut ow,
            )
        })?;
        Ok((px, oh as usize, ow as usize))
    }
}

impl Preview {
    /// 장 t 의 노이즈 기록: (자동, 네모로 맞춘 것 — boxes 가 있을 때). boxes = (x, y, w, h)
    pub fn profiles(
        &mut self,
        s: &Settings,
        t: i32,
        lo: i32,
        hi: i32,
        boxes: &[(i32, i32, i32, i32)],
    ) -> Result<(Vec<f64>, Option<Vec<f64>>)> {
        let n = profile_len();
        let (mut a, mut b) = (vec![0.0; n], vec![0.0; n]);
        let flat: Vec<c_int> = boxes.iter().flat_map(|&(x, y, w, h)| [x, y, w, h]).collect();
        check(unsafe {
            ffi::vn_preview_profiles(self.0, s.0, t, lo, hi, flat.as_ptr(), boxes.len() as c_int, a.as_mut_ptr(), b.as_mut_ptr())
        })?;
        Ok((a, (!boxes.is_empty()).then_some(b)))
    }

    /// 자동 기록이 재는 8×8 칸(1 = 잼) → (값, 칸 높이, 칸 폭)
    pub fn noise_spots(&mut self, s: &Settings, t: i32, lo: i32, hi: i32) -> Result<(Vec<u8>, usize, usize)> {
        let (mut h, mut w) = (0, 0);
        check(unsafe { ffi::vn_preview_noise_spots(self.0, s.0, t, lo, hi, ptr::null_mut(), 0, &mut h, &mut w) })?;
        let mut v = vec![0u8; h as usize * w as usize];
        check(unsafe { ffi::vn_preview_noise_spots(self.0, s.0, t, lo, hi, v.as_mut_ptr(), v.len() as c_int, &mut h, &mut w) })?;
        Ok((v, h as usize, w as usize))
    }

    /// 손으로 잰 노이즈 기록을 미리보기에 고정(None = 자동)
    pub fn fix_profiles(&mut self, data: Option<&[f64]>) -> Result<()> {
        if data.is_some_and(|d| d.len() != profile_len()) {
            return Err(tr("노이즈 기록 크기가 다릅니다", "Noise profile size does not match").into());
        }
        check(unsafe { ffi::vn_preview_fix_profiles(self.0, data.map_or(ptr::null(), |d| d.as_ptr())) })
    }

    /// 한 번 잰 하늘 움직임(None = 없앰)
    pub fn hold_sky(&mut self, v: Option<&[f64]>) -> Result<()> {
        if v.is_some_and(|v| v.len() != SKY_MOTION_LEN) {
            return Err(tr("하늘 움직임 값 크기가 다릅니다", "Sky motion value size does not match").into());
        }
        check(unsafe { ffi::vn_preview_hold_sky(self.0, v.map_or(ptr::null(), |v| v.as_ptr())) })
    }

    /// 제자리 물체(넣는 장 크기, None = 없음) — 렌더(Renderer::steady)와 같은 값이면 같은 결과
    pub fn steady(&mut self, m: Option<(&[u8], usize, usize)>) -> Result<()> {
        if m.is_some_and(|(v, h, w)| v.len() != h * w) {
            return Err(tr("제자리 물체 지도 크기가 다릅니다", "Steady mask size does not match").into());
        }
        let (p, h, w) = m.map_or((ptr::null(), 0, 0), |(v, h, w)| (v.as_ptr(), h, w));
        check(unsafe { ffi::vn_preview_steady(self.0, p, h as c_int, w as c_int) })
    }
}

impl Drop for Preview {
    fn drop(&mut self) {
        unsafe { ffi::vn_preview_free(self.0) }
    }
}
