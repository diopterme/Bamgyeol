//! 완성본 창 처리기(cpp/src/render.h)와 그 결과
use std::ffi::c_int;
use std::ptr;

use super::{check, cstr, ffi, last_error, profile_len, CodeScale, Image, Result, Settings, SKY_MOTION_LEN};
use crate::lang::tr;

pub struct RendererSetup<'a> {
    pub settings: &'a Settings,
    pub transfer: &'a str,
    pub matrix: &'a str,
    pub start: i32,
    pub g: &'a [f64],
    pub cells: Option<(&'a [f64], usize)>, // (t·칸, 칸 수)
    pub sky: Option<(&'a [f32], usize, usize)>,
    pub sky_key: Option<i32>,
    pub strip_rows: i32,
    pub hold_aligned: bool, // 띠일 때 맞춘 이웃을 통째로 들고 씀(빠름, 메모리 이웃 수 × 장 한 장 더)
    pub gpu_lean: bool,     // GPU 메모리 아껴 쓰기(큰 장 통째: 원본을 GPU 에 안 남기고 장마다 차례로)
    pub compact: Option<CodeScale>,
}

/// 창 처리기: 장을 넣고(add_codes) 가운데 장 결과를 받음(submit·flush).
pub struct Renderer(*mut ffi::Opaque);
// add_codes(읽기 스레드)와 submit(본 스레드)은 엔진 안에서 잠금으로 지킴(render.h).
// 잠금 없이 엔진 상태를 바꾸는 fix_profiles·hold_sky 는 &mut self 라 다른 스레드와 같이 못 부름
unsafe impl Send for Renderer {}
unsafe impl Sync for Renderer {}

pub struct OutSpec<'a> {
    pub bits: i32,
    pub dither: f64,
    pub seed: u64,
    pub matrix: &'a str,
    pub down: i32,
}

impl Renderer {
    pub fn new(su: &RendererSetup) -> Result<Self> {
        let (cells, cells_c) = su.cells.map_or((ptr::null(), 0), |(c, n)| (c.as_ptr(), n as c_int));
        let (sky, sh, sw) = su.sky.map_or((ptr::null(), 0, 0), |(p, h, w)| (p.as_ptr(), h as c_int, w as c_int));
        let compact = su.compact.as_ref().map_or(ptr::null(), |c| c.as_ptr());
        let p = unsafe {
            ffi::vn_renderer_new(
                su.settings.0,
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
                su.strip_rows,
                su.hold_aligned as c_int,
                su.gpu_lean as c_int,
                compact,
            )
        };
        if p.is_null() {
            Err(last_error())
        } else {
            Ok(Renderer(p))
        }
    }

    /// 코드값 장 k 를 넣고 원본 미리보기(SDR 8비트)를 preview 에
    #[allow(clippy::too_many_arguments)] // C 함수 인자 그대로
    pub fn add_codes(
        &self,
        k: i32,
        codes: &[u16],
        h: usize,
        w: usize,
        cs: &CodeScale,
        matrix: &str,
        down: usize,
        preview: &mut [u8],
    ) -> Result<()> {
        assert_eq!(codes.len(), 3 * h * w);
        assert_eq!(preview.len(), h.checked_div(down).map_or(0, |ph| ph * (w / down) * 3)); // 0 = 원본 미리보기 안 만듦
        check(unsafe {
            ffi::vn_renderer_add_codes(
                self.0,
                k,
                codes.as_ptr(),
                h as c_int,
                w as c_int,
                cs.as_ptr(),
                cstr(matrix)?.as_ptr(),
                down as c_int,
                preview.as_mut_ptr(),
            )
        })
    }

    /// 장 k 를 넣음(엔진이 가져감)
    pub fn add(&self, k: i32, im: Image) -> Result<()> {
        check(unsafe { ffi::vn_renderer_add(self.0, k, im.0) })
    }

    pub fn submit(&self, t: i32, lo: i32, hi: i32, out: Option<&OutSpec>) -> Result<Option<Output>> {
        let m = out.map(|o| cstr(o.matrix)).transpose()?;
        let spec = out.map(|o| ffi::OutSpec {
            bits: o.bits,
            dither: o.dither,
            seed: o.seed,
            matrix: m.as_ref().unwrap().as_ptr(),
            down: o.down,
        });
        let mut done = ptr::null_mut();
        check(unsafe {
            ffi::vn_renderer_submit(self.0, t, lo, hi, spec.as_ref().map_or(ptr::null(), |s| s as *const _), &mut done)
        })?;
        Ok(Output::wrap(done))
    }

    pub fn flush(&self) -> Result<Option<Output>> {
        let mut done = ptr::null_mut();
        check(unsafe { ffi::vn_renderer_flush(self.0, &mut done) })?;
        Ok(Output::wrap(done))
    }
}

impl Renderer {
    /// 손으로 잰 노이즈 기록(평평한 배열, profile_len)을 영상 전체에 고정. 장을 넣기 전에
    pub fn fix_profiles(&mut self, data: &[f64]) -> Result<()> {
        if data.len() != profile_len() {
            return Err(tr("노이즈 기록 크기가 다릅니다", "Noise profile size does not match").into());
        }
        check(unsafe { ffi::vn_renderer_fix_profiles(self.0, data.as_ptr()) })
    }

    /// 한 번 잰 하늘 움직임(measure_sky 값, 설정 sky_hold 일 때 씀). 장을 넣기 전에
    pub fn hold_sky(&mut self, v: &[f64]) -> Result<()> {
        if v.len() != SKY_MOTION_LEN {
            return Err(tr("하늘 움직임 값 크기가 다릅니다", "Sky motion value size does not match").into());
        }
        check(unsafe { ffi::vn_renderer_hold_sky(self.0, v.as_ptr()) })
    }

    /// 제자리 물체(steady_objects 값, h×w = 하늘 지도 크기): 하늘 지도에서 빼고 둘레는 경계처럼 고름. 장을 넣기 전에
    pub fn steady(&mut self, m: &[u8], h: usize, w: usize) -> Result<()> {
        if m.len() != h * w {
            return Err(tr("제자리 물체 지도 크기가 다릅니다", "Steady mask size does not match").into());
        }
        check(unsafe { ffi::vn_renderer_steady(self.0, m.as_ptr(), h as c_int, w as c_int) })
    }
}

impl Drop for Renderer {
    fn drop(&mut self) {
        unsafe { ffi::vn_renderer_free(self.0) }
    }
}

/// 끝난 장: 결과 평면 또는 저장 코드값·미리보기.
pub struct Output(*mut ffi::Opaque);
unsafe impl Send for Output {}

impl Output {
    fn wrap(p: *mut ffi::Opaque) -> Option<Self> {
        if p.is_null() {
            None
        } else {
            Some(Output(p))
        }
    }
    pub fn frame(&self) -> i32 {
        unsafe { ffi::vn_output_frame(self.0) }
    }
    /// 결과 평면 → 저장 코드값·미리보기(이미 코드값이면 그대로)
    pub fn encode(&mut self, o: &OutSpec) -> Result<()> {
        if !unsafe { ffi::vn_output_codes(self.0, ptr::null_mut(), ptr::null_mut()) }.is_null() {
            return Ok(());
        }
        check(unsafe { ffi::vn_output_encode(self.0, o.bits, o.dither, o.seed, cstr(o.matrix)?.as_ptr(), o.down) })
    }
    /// (3, H, W) 코드값
    pub fn codes(&self) -> Option<&[u16]> {
        let (mut h, mut w) = (0, 0);
        let p = unsafe { ffi::vn_output_codes(self.0, &mut h, &mut w) };
        (!p.is_null()).then(|| unsafe { std::slice::from_raw_parts(p, 3 * h as usize * w as usize) })
    }
    pub fn dims(&self) -> Result<(usize, usize)> {
        let (mut h, mut w) = (0, 0);
        check(unsafe { ffi::vn_output_dims(self.0, &mut h, &mut w) })?;
        Ok((h as usize, w as usize))
    }
    /// 결과 → 인터리브 R'G'B'
    pub fn rgb(&self, matrix: &str) -> Result<Vec<f32>> {
        let (h, w) = self.dims()?;
        let mut out = vec![0f32; h * w * 3];
        check(unsafe { ffi::vn_output_rgb(self.0, cstr(matrix)?.as_ptr(), out.as_mut_ptr()) })?;
        Ok(out)
    }
    /// 결과 미리보기(SDR 8비트)
    pub fn sdr(&self, matrix: &str, down: usize) -> Result<Vec<u8>> {
        let (h, w) = self.dims()?;
        let mut out = vec![0u8; (h / down) * (w / down) * 3];
        check(unsafe { ffi::vn_output_sdr(self.0, cstr(matrix)?.as_ptr(), down as c_int, out.as_mut_ptr()) })?;
        Ok(out)
    }
    /// (h, w, 3) 8비트 SDR(저장 코드값과 같이 만든 것)
    pub fn preview(&self) -> Option<&[u8]> {
        let (mut h, mut w) = (0, 0);
        let p = unsafe { ffi::vn_output_preview(self.0, &mut h, &mut w) };
        (!p.is_null() && h > 0).then(|| unsafe { std::slice::from_raw_parts(p, 3 * h as usize * w as usize) })
    }
}

impl Drop for Output {
    fn drop(&mut self) {
        unsafe { ffi::vn_output_free(self.0) }
    }
}
