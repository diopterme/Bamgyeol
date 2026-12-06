//! C++ 엔진(cpp/capi/vn_c.h)의 안전한 감싸개. 오류는 엔진이 준 한국어 문장 그대로 String 으로.
use std::ffi::{c_char, c_int, CStr, CString};
use std::ptr;

use crate::lang::tr;

mod ffi;
mod preview;
mod renderer;

pub use preview::{Pixels, Preview, PreviewSetup};
pub use renderer::{OutSpec, Output, Renderer, RendererSetup};

pub use crate::Result;

/// GPU 메모리 부족 실패(vn_c.h VN_ERR_GPU_OOM)면 오류 문장 앞에 붙는 표식 — 조각 프로세스 기록에서 render.rs 가 찾음
pub const GPU_OOM_MARK: &str = "[GPU 메모리 부족]";
const VN_ERR_GPU_OOM: c_int = -2;

fn last_error() -> String {
    let msg = unsafe { CStr::from_ptr(ffi::vn_last_error()) }.to_string_lossy().into_owned();
    if unsafe { ffi::vn_last_error_code() } == VN_ERR_GPU_OOM {
        format!("{GPU_OOM_MARK} {msg}")
    } else {
        msg
    }
}

fn check(code: c_int) -> Result<()> {
    if code == 0 {
        Ok(())
    } else {
        Err(last_error())
    }
}

/// 이 크레이트가 맞춰 쓴 C ABI 판(vn_c.h VN_ABI_VERSION)
const ABI_VERSION: c_int = 1;

/// 링크된 엔진이 이 감싸개와 같은 ABI 판인지. 처음 엔진을 쓰기 전에 부름
pub fn check_abi() -> Result<()> {
    let got = unsafe { ffi::vn_abi_version() };
    if got == ABI_VERSION {
        Ok(())
    } else {
        Err(crate::t!(
            "엔진 판이 맞지 않습니다(엔진 ABI {got}, 기대 {ABI_VERSION}): 다시 빌드하세요",
            "Engine version mismatch (engine ABI {got}, expected {ABI_VERSION}): rebuild"
        ))
    }
}

/// 설정 값·경로가 C 로 가므로 글자 안 0 바이트는 오류로(C 쪽이 거기서 글이 끝난 줄 앎)
fn cstr(s: &str) -> Result<CString> {
    CString::new(s).map_err(|_| crate::t!("글자 안에 0 바이트가 있습니다: {}", "Text contains a zero byte: {}", s.escape_debug()))
}

pub fn set_threads(n: usize) {
    unsafe { ffi::vn_set_threads(n as c_int) }
}
/// 이 스레드의 계산은 일꾼 없이(저장 스레드가 본 계산의 일꾼을 빼앗지 않게)
pub fn set_serial_here(on: bool) {
    unsafe { ffi::vn_set_serial_here(on as c_int) }
}
pub fn gpu_available() -> bool {
    unsafe { ffi::vn_gpu_available() != 0 }
}
/// 이 프로세스의 계산에 GPU 를 쓸지(없으면 엔진이 알아서 CPU). 분석·조각 프로세스는 --gpu 인자로 받아 이걸 부름
pub fn set_gpu(on: bool) {
    unsafe { ffi::vn_set_gpu(on as c_int) }
}
pub fn gpu_encode_supported() -> bool {
    unsafe { ffi::vn_gpu_encode_supported() != 0 }
}
/// 따로 달린 GPU 메모리(GB). 맥(메모리 나눠 씀)·GPU 없음 = 0
pub fn gpu_memory_gb() -> f64 {
    unsafe { ffi::vn_gpu_memory_gb() }
}
pub fn total_memory_gb() -> f64 {
    unsafe { ffi::vn_total_memory_gb() }
}

/// 설정(기본값 = lab/jobs.py DEFAULTS, 엔진이 검사).
pub struct Settings(*mut ffi::Opaque);
unsafe impl Send for Settings {}
unsafe impl Sync for Settings {}

impl Settings {
    /// JSON 객체(사용자가 바꾼 값만)로 만들고 검사.
    pub fn from_json(v: &serde_json::Value) -> Result<Self> {
        let s = Settings(unsafe { ffi::vn_settings_new() });
        let obj = v.as_object().ok_or(tr("설정은 {이름: 값} 이어야 합니다", "Settings must be {name: value}"))?;
        for (k, val) in obj {
            let text = match val {
                serde_json::Value::String(t) => t.clone(),
                serde_json::Value::Array(a) => a.iter().map(|x| x.to_string()).collect::<Vec<_>>().join(","),
                other => other.to_string(),
            };
            check(unsafe { ffi::vn_settings_set(s.0, cstr(k)?.as_ptr(), cstr(&text)?.as_ptr()) })?;
        }
        check(unsafe { ffi::vn_settings_validate(s.0) })?;
        Ok(s)
    }

    pub fn get(&self, key: &str) -> String {
        let k = CString::new(key).expect("설정 이름은 코드에 적은 글자");
        let n = unsafe { ffi::vn_settings_get(self.0, k.as_ptr(), ptr::null_mut(), 0) };
        assert!(n >= 0, "모르는 설정 이름: {key}");
        let mut buf = vec![0u8; n as usize + 1];
        unsafe { ffi::vn_settings_get(self.0, k.as_ptr(), buf.as_mut_ptr() as *mut c_char, buf.len()) };
        buf.truncate(n as usize);
        String::from_utf8(buf).expect("설정 값은 UTF-8")
    }
    pub fn flag(&self, key: &str) -> bool {
        self.get(key) == "true"
    }
    pub fn num(&self, key: &str) -> f64 {
        self.get(key).parse().expect("숫자 설정")
    }
    /// 겹치기 앞쪽(지나간) 장 수
    pub fn reach(&self) -> i32 {
        unsafe { ffi::vn_reach(self.0) }
    }
    /// 겹치기 뒤쪽(앞으로 올) 장 수 — 잔상은 0
    pub fn ahead(&self) -> i32 {
        unsafe { ffi::vn_ahead(self.0) }
    }
}

/// 화면용 설정 표 JSON(엔진에 든 것 = 검사와 같은 표)
pub fn settings_schema() -> String {
    unsafe { CStr::from_ptr(ffi::vn_settings_schema()) }.to_string_lossy().into_owned()
}

impl Drop for Settings {
    fn drop(&mut self) {
        unsafe { ffi::vn_settings_free(self.0) }
    }
}

/// (Y 검은점, Y 폭, C 가운데, C 폭)
pub type CodeScale = [f64; 4];

/// 장 한 장(엔진 안 Y·Cb·Cr 실수).
pub struct Image(*mut ffi::Opaque);
unsafe impl Send for Image {}

impl Image {
    pub fn from_codes(codes: &[u16], h: usize, w: usize, cs: &CodeScale) -> Result<Self> {
        assert_eq!(codes.len(), 3 * h * w);
        let p = unsafe { ffi::vn_image_from_codes(codes.as_ptr(), h as c_int, w as c_int, cs.as_ptr()) };
        if p.is_null() {
            Err(last_error())
        } else {
            Ok(Image(p))
        }
    }
    /// 선형 밝기(분석용 작은 장)
    pub fn luma_small(&self, transfer: &str, matrix: &str, out: &mut [f32]) -> Result<()> {
        let (h, w) = self.dims();
        if out.len() != h * w {
            return Err(tr("밝기 자리 크기가 장과 다릅니다", "Brightness buffer size does not match the frame").into());
        }
        check(unsafe { ffi::vn_luma_small(self.0, cstr(transfer)?.as_ptr(), cstr(matrix)?.as_ptr(), out.as_mut_ptr()) })
    }
}

impl Image {
    /// 인터리브 R'G'B' → 장. small > 0 이면 폭이 small 언저리가 되게 칸 평균(분석용)
    pub fn from_rgb(rgb: &[f32], h: usize, w: usize, small: i32, matrix: &str) -> Result<Self> {
        assert_eq!(rgb.len(), 3 * h * w);
        let p = unsafe { ffi::vn_image_from_rgb(rgb.as_ptr(), h as c_int, w as c_int, small, cstr(matrix)?.as_ptr()) };
        if p.is_null() {
            Err(last_error())
        } else {
            Ok(Image(p))
        }
    }
    pub fn dims(&self) -> (usize, usize) {
        let (mut h, mut w) = (0, 0);
        unsafe { ffi::vn_image_dims(self.0, &mut h, &mut w) };
        (h as usize, w as usize)
    }
    /// f×f 칸 평균으로 줄인 새 장
    pub fn down(&self, f: usize) -> Result<Self> {
        let p = unsafe { ffi::vn_image_down(self.0, f as c_int) };
        if p.is_null() {
            Err(last_error())
        } else {
            Ok(Image(p))
        }
    }
    /// 원본 미리보기(SDR 8비트, (h/down)·(w/down)·3)
    pub fn preview(&self, matrix: &str, down: usize) -> Result<Vec<u8>> {
        let (h, w) = self.dims();
        let mut out = vec![0u8; (h / down) * (w / down) * 3];
        check(unsafe { ffi::vn_image_preview(self.0, cstr(matrix)?.as_ptr(), down as c_int, out.as_mut_ptr()) })?;
        Ok(out)
    }
}

/// 원본 (밝기 방식, 색 상자) → 저장 (밝기 방식, 색 상자). HDR→SDR 이면 톤매핑(media_out.match_source)
pub fn convert_rgb(rgb: &mut [f32], src: (&str, &str), dst: (&str, &str), peak_nits: f64) -> Result<()> {
    check(unsafe {
        ffi::vn_convert_rgb(
            rgb.as_mut_ptr(),
            rgb.len() / 3,
            cstr(src.0)?.as_ptr(),
            cstr(src.1)?.as_ptr(),
            cstr(dst.0)?.as_ptr(),
            cstr(dst.1)?.as_ptr(),
            peak_nits,
        )
    })
}

fn path_cstr(p: &std::path::Path) -> Result<CString> {
    cstr(&p.to_string_lossy())
}

/// 이 판에 앱 안 JXL 저장(libjxl)이 있나. VN_CJXL=1 이면 늘 cjxl(비교·시험용)
pub fn jxl_available() -> bool {
    std::env::var("VN_CJXL").as_deref() != Ok("1") && unsafe { ffi::vn_jxl_available() } == 1
}

/// JXL 저장: cjxl `-d distance -e effort --override_bitdepth=bits -x color_space=… [--intensity_target=peak]` 과 같은 파일
#[allow(clippy::too_many_arguments)]
pub fn jxl_save(
    path: &std::path::Path,
    rgb: &[f32],
    h: usize,
    w: usize,
    bits: u32,
    effort: u32,
    distance: f64,
    peak: Option<u32>,
    primaries: &str,
    transfer: &str,
) -> Result<()> {
    assert_eq!(rgb.len(), h * w * 3);
    check(unsafe {
        ffi::vn_jxl_save(
            path_cstr(path)?.as_ptr(),
            rgb.as_ptr(),
            h as c_int,
            w as c_int,
            bits as c_int,
            effort as c_int,
            distance,
            peak.map_or(0.0, f64::from),
            cstr(primaries)?.as_ptr(),
            cstr(transfer)?.as_ptr(),
        )
    })
}

/// RAW 크기 (높이, 폭)
pub fn raw_size(path: &std::path::Path) -> Result<(usize, usize)> {
    let (mut h, mut w) = (0, 0);
    check(unsafe { ffi::vn_raw_size(path_cstr(path)?.as_ptr(), &mut h, &mut w) })?;
    Ok((h as usize, w as usize))
}

/// RAW → 장(고장 점 고쳐 현상, PQ·bt2020). small > 0 = 반 크기 현상 + 줄임(분석용)
pub fn raw_image(path: &std::path::Path, small: i32) -> Result<Image> {
    let p = unsafe { ffi::vn_raw_image(path_cstr(path)?.as_ptr(), small) };
    if p.is_null() {
        Err(format!("{}: {}", path.display(), last_error()))
    } else {
        Ok(Image(p))
    }
}

/// 사진 저장용 정수(dither 0 이면 파이썬 media_out.to_ints 와 같은 값)
const QUANTIZE_THREADS: usize = 4;

/// 사진 저장 정수로: 저장 일꾼은 엔진 일꾼을 안 쓰므로(set_serial_here) 토막 내 스레드 몇 개로(값 같음)
pub fn quantize_rgb(rgb: &[f32], bits: u32, dither: f64, seed: u64) -> Result<Vec<u16>> {
    let mut out = vec![0u16; rgb.len()];
    let per = rgb.len().div_ceil(QUANTIZE_THREADS).max(1);
    std::thread::scope(|sc| {
        let parts: Vec<_> = rgb
            .chunks(per)
            .zip(out.chunks_mut(per))
            .enumerate()
            .map(|(k, (src, dst))| {
                sc.spawn(move || {
                    set_serial_here(true);
                    check(unsafe {
                        ffi::vn_quantize_rgb_at(src.as_ptr(), src.len(), bits as c_int, dither, seed, k * per, dst.as_mut_ptr())
                    })
                })
            })
            .collect();
        parts.into_iter().try_for_each(|h| {
            h.join().map_err(|_| tr("정수로 바꾸기 스레드가 죽었습니다", "Integer conversion thread died").to_string())?
        })
    })?;
    Ok(out)
}

impl Drop for Image {
    fn drop(&mut self) {
        unsafe { ffi::vn_image_free(self.0) }
    }
}

/// 부분 깜빡임 칸 수 (세로, 가로)
pub fn flicker_grid(h: usize, w: usize, s: &Settings) -> Result<(usize, usize)> {
    let (mut gy, mut gx) = (0, 0);
    check(unsafe { ffi::vn_flicker_grid(h as c_int, w as c_int, s.0, &mut gy, &mut gx) })?;
    Ok((gy as usize, gx as usize))
}

/// 깜빡임 분석: (장마다 전체 곱, 장마다 칸 곱 t·gy·gx)
pub fn flicker_analysis(lumas: &[f32], t: usize, h: usize, w: usize, s: &Settings) -> Result<(Vec<f64>, Vec<f64>)> {
    if lumas.len() != t * h * w {
        return Err(tr("밝기 개수가 장 수 × 크기와 다릅니다", "Brightness count does not match frames × size").into());
    }
    let (gy, gx) = flicker_grid(h, w, s)?;
    let mut g = vec![0.0; t];
    let mut cells = vec![0.0; t * gy * gx];
    check(unsafe {
        ffi::vn_flicker_analysis(lumas.as_ptr(), t as c_int, h as c_int, w as c_int, s.0, g.as_mut_ptr(), cells.as_mut_ptr())
    })?;
    Ok((g, cells))
}

/// 하늘 지도(가운데 mid, 앞뒤 7장 것만 씀 — 나머지 None 가능), h·w = 장 크기
pub fn find_sky(frames: &[Option<Image>], mid: usize, h: usize, w: usize) -> Result<Vec<f32>> {
    let mid_dims = frames.get(mid).and_then(Option::as_ref).ok_or(tr("가운데 장이 없습니다", "Middle frame is missing"))?.dims();
    if frames.iter().flatten().any(|im| im.dims() != mid_dims) || mid_dims != (h, w) {
        return Err(tr("하늘 지도용 장 크기가 서로 다릅니다", "Frames for the sky mask differ in size").into());
    }
    let ptrs: Vec<*const ffi::Opaque> = frames.iter().map(|f| f.as_ref().map_or(ptr::null(), |im| im.0 as *const _)).collect();
    let mut out = vec![0f32; h * w];
    check(unsafe { ffi::vn_find_sky(ptrs.as_ptr(), ptrs.len() as c_int, mid as c_int, out.as_mut_ptr()) })?;
    Ok(out)
}

/// 하늘 움직임 숫자 줄 길이(vn_c.h VN_SKY_MOTION_LEN)
pub const SKY_MOTION_LEN: usize = 32;

/// 제자리 물체를 찾을 장 수(cpp/src/steady.h SD_FRAMES)
pub const STEADY_FRAMES: usize = 7;

/// 제자리 물체(칠한 하늘 안 전깃줄·전봇대, cpp/src/steady.h): 안 옮긴 STEADY_FRAMES 장 → 장 크기 0/1. 없으면 None
pub fn steady_objects(frames: &[Image]) -> Result<Option<Vec<u8>>> {
    let (h, w) = frames.first().ok_or(tr("장이 없습니다", "No frames"))?.dims();
    if frames.len() != STEADY_FRAMES || frames.iter().any(|im| im.dims() != (h, w)) {
        return Err(tr("제자리 물체는 같은 크기 7장으로 찾습니다", "Steady objects need 7 frames of the same size").into());
    }
    let ptrs: Vec<*const ffi::Opaque> = frames.iter().map(|im| im.0 as *const _).collect();
    let (mut out, mut any) = (vec![0u8; h * w], 0);
    check(unsafe { ffi::vn_steady_objects(ptrs.as_ptr(), ptrs.len() as c_int, out.as_mut_ptr(), &mut any) })?;
    Ok((any != 0).then_some(out))
}

/// 하늘 움직임 한 번 재기(설정 sky_hold): frames[mid] 기준 다른 장(원본 차례, 같은 크기)으로. 못 재면 None.
/// steady = 제자리 물체(장 크기, None 이면 장이 7장일 때 엔진이 그 장들로 찾음)
pub fn measure_sky(frames: &[Image], mid: usize, sky: &[f32], steady: Option<&[u8]>) -> Result<Option<Vec<f64>>> {
    let (h, w) = frames.get(mid).ok_or(tr("가운데 장이 없습니다", "Middle frame is missing"))?.dims();
    if sky.len() != h * w {
        return Err(tr("하늘 지도 크기가 장과 다릅니다", "Sky mask size does not match the frame").into());
    }
    if frames.iter().any(|im| im.dims() != (h, w)) {
        return Err(tr("하늘 움직임을 잴 장 크기가 서로 다릅니다", "Frames for measuring sky motion differ in size").into());
    }
    if steady.is_some_and(|m| m.len() != h * w) {
        return Err(tr("제자리 물체 지도 크기가 장과 다릅니다", "Steady mask size does not match the frame").into());
    }
    let ptrs: Vec<*const ffi::Opaque> = frames.iter().map(|im| im.0 as *const _).collect();
    let (mut out, mut found) = (vec![0f64; SKY_MOTION_LEN], 0);
    check(unsafe {
        ffi::vn_measure_sky(
            ptrs.as_ptr(),
            ptrs.len() as c_int,
            mid as c_int,
            sky.as_ptr(),
            steady.map_or(ptr::null(), <[u8]>::as_ptr),
            out.as_mut_ptr(),
            &mut found,
        )
    })?;
    Ok((found != 0).then_some(out))
}

/// ref 와 gap 장 떨어진 img 사이에 땅 통째 밀림(카메라 움직임)이 보이나
pub fn ground_moves(r: &Image, img: &Image, gap: i32) -> Result<bool> {
    let mut moved = 0;
    check(unsafe { ffi::vn_ground_moves(r.0, img.0, gap, &mut moved) })?;
    Ok(moved != 0)
}

/// 하늘·땅 나누기: r 과 gap 장 떨어진 img 만으로 r 크기 하늘 지도(0~1)
pub fn sky_split(r: &Image, img: &Image, gap: i32) -> Result<Vec<f32>> {
    let (h, w) = r.dims();
    let mut out = vec![0f32; h * w];
    check(unsafe { ffi::vn_sky_split(r.0, img.0, gap, out.as_mut_ptr()) })?;
    Ok(out)
}

/// 하늘 움직임: r 의 점들(x, y 번갈아)이 gap 장 떨어진 img 에서 어디인지. 별이 모자라 못 찾으면 None
pub fn sky_map_points(r: &Image, img: &Image, gap: i32, xy: &[f64]) -> Result<Option<Vec<f64>>> {
    if !xy.len().is_multiple_of(2) {
        return Err(tr("점은 x, y 짝이어야 합니다", "Points must be x, y pairs").into());
    }
    let mut out = vec![0.0; xy.len()];
    let mut found = 0;
    check(unsafe {
        ffi::vn_sky_map_points(r.0, img.0, gap, xy.as_ptr(), (xy.len() / 2) as c_int, out.as_mut_ptr(), &mut found)
    })?;
    Ok((found != 0).then_some(out))
}

/// 노이즈 기록 (대역 수, 밝기 구간 수)
pub fn profile_size() -> (usize, usize) {
    let (mut nb, mut bins) = (0, 0);
    unsafe { ffi::vn_profile_size(&mut nb, &mut bins) };
    (nb as usize, bins as usize)
}

/// 평평한 노이즈 기록 길이 = 3 × (구간+1 + 대역×구간)
pub fn profile_len() -> usize {
    let (nb, bins) = profile_size();
    3 * (bins + 1 + nb * bins)
}

/// 평평한 기록 → 저장 JSON(lab/noise_tools.save_profiles 와 같은 모양: version·meta·channels[edges, sigma[대역][구간]])
pub fn profiles_to_json(flat: &[f64], meta: serde_json::Value) -> serde_json::Value {
    let (nb, bins) = profile_size();
    let per = bins + 1 + nb * bins;
    let ch: Vec<serde_json::Value> = (0..3)
        .map(|c| {
            let d = &flat[c * per..(c + 1) * per];
            let sigma: Vec<&[f64]> = (0..nb).map(|b| &d[bins + 1 + b * bins..bins + 1 + (b + 1) * bins]).collect();
            serde_json::json!({"edges": &d[..bins + 1], "sigma": sigma})
        })
        .collect();
    serde_json::json!({"version": 1, "meta": meta, "channels": ch})
}

/// 저장 JSON → 평평한 기록(크기·값 검사)
pub fn profiles_from_json(v: &serde_json::Value) -> Result<Vec<f64>> {
    if v["version"] != 1 {
        return Err(crate::t!("노이즈 기록 형식이 다릅니다: {}", "Unknown noise profile format: {}", v["version"]));
    }
    let (nb, bins) = profile_size();
    let chs = v["channels"]
        .as_array()
        .filter(|a| a.len() == 3)
        .ok_or(tr("노이즈 기록에 채널 3개가 없습니다", "Noise profile does not have 3 channels"))?;
    let nums = |x: &serde_json::Value, n: usize| -> Result<Vec<f64>> {
        let a = x
            .as_array()
            .filter(|a| a.len() == n)
            .ok_or(tr("노이즈 기록 크기가 다릅니다", "Noise profile size does not match"))?;
        a.iter()
            .map(|y| {
                y.as_f64()
                    .filter(|f| f.is_finite())
                    .ok_or_else(|| tr("노이즈 기록 값이 숫자가 아닙니다", "Noise profile value is not a number").to_string())
            })
            .collect()
    };
    let mut out = Vec::with_capacity(profile_len());
    for c in chs {
        out.extend(nums(&c["edges"], bins + 1)?);
        let sg = c["sigma"]
            .as_array()
            .filter(|a| a.len() == nb)
            .ok_or(tr("노이즈 기록 대역 수가 다릅니다", "Noise profile band count does not match"))?;
        for b in sg {
            out.extend(nums(b, bins)?);
        }
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn quantize_split_same() {
        // 토막 내 여러 스레드로 바꿔도 한 번에 바꾼 것과 같은 값(디더 결은 장 안 자리로)
        let rgb: Vec<f32> = (0..30_011).map(|i| ((i * 7919) % 1000) as f32 / 999.0).collect();
        for dither in [0.0, 1.0] {
            let mut whole = vec![0u16; rgb.len()];
            check(unsafe { ffi::vn_quantize_rgb_at(rgb.as_ptr(), rgb.len(), 16, dither, 5, 0, whole.as_mut_ptr()) }).unwrap();
            assert_eq!(quantize_rgb(&rgb, 16, dither, 5).unwrap(), whole);
        }
    }

    #[test]
    fn flicker_one_frame_finite() {
        // 한 장만 렌더(--count 1)해도 깜빡임 값이 NaN 이 아니어야 함(NaN 이면 결과가 검게 나옴)
        let (h, w) = (72, 128);
        let lumas: Vec<f32> = (0..h * w).map(|i| 0.1 + (i % 17) as f32 * 0.01).collect();
        let (g, cells) = flicker_analysis(&lumas, 1, h, w, &Settings::from_json(&serde_json::json!({})).unwrap()).unwrap();
        assert!(g.iter().chain(&cells).all(|v| v.is_finite()), "g {g:?} cells {:?}", &cells[..4]);
    }
}
