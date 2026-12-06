//! cpp/capi/vn_c.h 선언(손으로 맞춤 — 함수를 바꾸면 vn_c.h 의 VN_ABI_VERSION 도 올림)
use std::ffi::{c_char, c_double, c_int};
#[repr(C)]
pub struct Opaque {
    _p: [u8; 0],
}
#[repr(C)]
pub struct OutSpec {
    pub bits: c_int,
    pub dither: c_double,
    pub seed: u64,
    pub matrix: *const c_char,
    pub down: c_int,
}
extern "C" {
    pub fn vn_abi_version() -> c_int;
    pub fn vn_last_error() -> *const c_char;
    pub fn vn_last_error_code() -> c_int;
    pub fn vn_set_threads(n: c_int);
    pub fn vn_set_serial_here(on: c_int);
    pub fn vn_gpu_available() -> c_int;
    pub fn vn_set_gpu(on: c_int);
    pub fn vn_gpu_encode_supported() -> c_int;
    pub fn vn_gpu_memory_gb() -> c_double;
    pub fn vn_total_memory_gb() -> c_double;
    pub fn vn_settings_new() -> *mut Opaque;
    pub fn vn_settings_free(s: *mut Opaque);
    pub fn vn_settings_set(s: *mut Opaque, key: *const c_char, value: *const c_char) -> c_int;
    pub fn vn_settings_validate(s: *const Opaque) -> c_int;
    pub fn vn_settings_get(s: *const Opaque, key: *const c_char, buf: *mut c_char, len: usize) -> c_int;
    pub fn vn_settings_schema() -> *const c_char;
    pub fn vn_reach(s: *const Opaque) -> c_int;
    pub fn vn_ahead(s: *const Opaque) -> c_int;
    pub fn vn_image_from_codes(codes: *const u16, h: c_int, w: c_int, cs: *const c_double) -> *mut Opaque;
    pub fn vn_image_free(im: *mut Opaque);
    pub fn vn_luma_small(im: *const Opaque, transfer: *const c_char, matrix: *const c_char, out: *mut f32) -> c_int;
    pub fn vn_flicker_grid(h: c_int, w: c_int, s: *const Opaque, gy: *mut c_int, gx: *mut c_int) -> c_int;
    pub fn vn_flicker_analysis(
        lumas: *const f32,
        t: c_int,
        h: c_int,
        w: c_int,
        s: *const Opaque,
        g: *mut c_double,
        cells: *mut c_double,
    ) -> c_int;
    pub fn vn_find_sky(frames: *const *const Opaque, n: c_int, mid: c_int, out: *mut f32) -> c_int;
    pub fn vn_ground_moves(r: *const Opaque, i: *const Opaque, gap: c_int, moved: *mut c_int) -> c_int;
    pub fn vn_sky_map_points(
        r: *const Opaque,
        i: *const Opaque,
        gap: c_int,
        xy: *const c_double,
        n: c_int,
        out: *mut c_double,
        found: *mut c_int,
    ) -> c_int;
    pub fn vn_sky_split(r: *const Opaque, i: *const Opaque, gap: c_int, out: *mut f32) -> c_int;
    pub fn vn_renderer_new(
        s: *const Opaque,
        transfer: *const c_char,
        matrix: *const c_char,
        start: c_int,
        g: *const c_double,
        t: c_int,
        cells: *const c_double,
        cells_c: c_int,
        sky: *const f32,
        sky_h: c_int,
        sky_w: c_int,
        sky_key: c_int,
        strip_rows: c_int,
        hold_aligned: c_int,
        gpu_lean: c_int,
        compact: *const c_double,
    ) -> *mut Opaque;
    pub fn vn_renderer_free(r: *mut Opaque);
    pub fn vn_renderer_add_codes(
        r: *mut Opaque,
        k: c_int,
        codes: *const u16,
        h: c_int,
        w: c_int,
        cs: *const c_double,
        matrix: *const c_char,
        down: c_int,
        preview: *mut u8,
    ) -> c_int;
    pub fn vn_renderer_submit(
        r: *mut Opaque,
        t: c_int,
        lo: c_int,
        hi: c_int,
        out: *const OutSpec,
        done: *mut *mut Opaque,
    ) -> c_int;
    pub fn vn_renderer_flush(r: *mut Opaque, done: *mut *mut Opaque) -> c_int;
    pub fn vn_output_frame(o: *const Opaque) -> c_int;
    pub fn vn_output_encode(
        o: *mut Opaque,
        bits: c_int,
        dither: c_double,
        seed: u64,
        matrix: *const c_char,
        down: c_int,
    ) -> c_int;
    pub fn vn_output_codes(o: *const Opaque, h: *mut c_int, w: *mut c_int) -> *const u16;
    pub fn vn_output_preview(o: *const Opaque, ph: *mut c_int, pw: *mut c_int) -> *const u8;
    pub fn vn_output_free(o: *mut Opaque);
    pub fn vn_image_from_rgb(rgb: *const f32, h: c_int, w: c_int, small: c_int, matrix: *const c_char) -> *mut Opaque;
    pub fn vn_image_dims(im: *const Opaque, h: *mut c_int, w: *mut c_int) -> c_int;
    pub fn vn_image_down(im: *const Opaque, f: c_int) -> *mut Opaque;
    pub fn vn_image_preview(im: *const Opaque, matrix: *const c_char, down: c_int, out: *mut u8) -> c_int;
    pub fn vn_renderer_add(r: *mut Opaque, k: c_int, im: *mut Opaque) -> c_int;
    pub fn vn_output_dims(o: *const Opaque, h: *mut c_int, w: *mut c_int) -> c_int;
    pub fn vn_output_rgb(o: *const Opaque, matrix: *const c_char, out: *mut f32) -> c_int;
    pub fn vn_output_sdr(o: *const Opaque, matrix: *const c_char, down: c_int, out: *mut u8) -> c_int;
    pub fn vn_quantize_rgb_at(
        rgb: *const f32,
        n: usize,
        bits: c_int,
        dither: c_double,
        seed: u64,
        off: usize,
        out: *mut u16,
    ) -> c_int;
    pub fn vn_convert_rgb(
        rgb: *mut f32,
        pixels: usize,
        st: *const c_char,
        sp: *const c_char,
        dt: *const c_char,
        dp: *const c_char,
        peak: c_double,
    ) -> c_int;
    pub fn vn_preview_new(
        transfer: *const c_char,
        matrix: *const c_char,
        start: c_int,
        g: *const c_double,
        t: c_int,
        cells: *const c_double,
        cells_c: c_int,
        sky: *const f32,
        sky_h: c_int,
        sky_w: c_int,
        sky_key: c_int,
    ) -> *mut Opaque;
    pub fn vn_preview_free(p: *mut Opaque);
    pub fn vn_preview_add(p: *mut Opaque, k: c_int, im: *mut Opaque) -> c_int;
    pub fn vn_preview_keep(p: *mut Opaque, lo: c_int, hi: c_int) -> c_int;
    pub fn vn_preview_analysis(
        p: *mut Opaque,
        g: *const c_double,
        t: c_int,
        cells: *const c_double,
        cells_c: c_int,
        sky: *const f32,
        sky_h: c_int,
        sky_w: c_int,
        sky_key: c_int,
        drift_x: c_double,
        drift_y: c_double,
    ) -> c_int;
    pub fn vn_preview_region(
        p: *mut Opaque,
        s: *const Opaque,
        t: c_int,
        lo: c_int,
        hi: c_int,
        x: c_int,
        y: c_int,
        w: c_int,
        h: c_int,
        down: c_int,
        original: c_int,
        sdr: *mut u8,
        linear: *mut f32,
        out_h: *mut c_int,
        out_w: *mut c_int,
    ) -> c_int;
    pub fn vn_profile_size(nb: *mut c_int, nbins: *mut c_int);
    pub fn vn_preview_profiles(
        p: *mut Opaque,
        s: *const Opaque,
        t: c_int,
        lo: c_int,
        hi: c_int,
        boxes: *const c_int,
        n: c_int,
        auto_out: *mut c_double,
        box_out: *mut c_double,
    ) -> c_int;
    pub fn vn_preview_fix_profiles(p: *mut Opaque, data: *const c_double) -> c_int;
    pub fn vn_preview_noise_spots(
        p: *mut Opaque,
        s: *const Opaque,
        t: c_int,
        lo: c_int,
        hi: c_int,
        out: *mut u8,
        cap: c_int,
        h: *mut c_int,
        w: *mut c_int,
    ) -> c_int;
    pub fn vn_renderer_fix_profiles(r: *mut Opaque, data: *const c_double) -> c_int;
    pub fn vn_renderer_hold_sky(r: *mut Opaque, v: *const c_double) -> c_int;
    pub fn vn_preview_hold_sky(p: *mut Opaque, v: *const c_double) -> c_int;
    pub fn vn_measure_sky(
        frames: *const *const Opaque,
        n: c_int,
        mid: c_int,
        sky: *const f32,
        steady: *const u8,
        out: *mut c_double,
        found: *mut c_int,
    ) -> c_int;
    pub fn vn_steady_objects(frames: *const *const Opaque, n: c_int, out: *mut u8, any: *mut c_int) -> c_int;
    pub fn vn_renderer_steady(r: *mut Opaque, m: *const u8, h: c_int, w: c_int) -> c_int;
    pub fn vn_preview_steady(p: *mut Opaque, m: *const u8, h: c_int, w: c_int) -> c_int;
    pub fn vn_raw_size(path: *const c_char, h: *mut c_int, w: *mut c_int) -> c_int;
    pub fn vn_raw_image(path: *const c_char, small: c_int) -> *mut Opaque;
    pub fn vn_jxl_available() -> c_int;
    pub fn vn_jxl_save(
        path: *const c_char,
        rgb: *const f32,
        h: c_int,
        w: c_int,
        bits: c_int,
        effort: c_int,
        distance: c_double,
        peak: c_double,
        primaries: *const c_char,
        transfer: *const c_char,
    ) -> c_int;
}
