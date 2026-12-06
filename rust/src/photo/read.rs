//! 사진 읽기: 목록·형식별 풀기·원본 정보
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::process::Stdio;

use crate::engine::{self, Image, Result};
use crate::lang::tr;
use crate::media::MediaInfo;

use super::{ext_of, run, FPS, PHOTO_EXT, RAW_EXT, SMALL_WIDTH, TOOL_ERROR_CHARS};

/// 깜빡임 한 번 더 1단계가 미리 적어 둔 장 목록(아직 다 안 만들어졌거나 다 쓴 장은 지워져 있어도 장 번호가 같게)
fn planned_photos(folder: &str) -> Option<Vec<PathBuf>> {
    let text = std::fs::read_to_string(Path::new(folder).join(crate::again::PLANNED)).ok()?;
    Some(text.lines().filter(|l| !l.is_empty()).map(|l| Path::new(folder).join(l)).collect())
}

/// 사진만 이름 순. RAW 와 다른 사진이 섞여 있으면 RAW 만(라이트룸 폴더의 미리보기 JPG 등).
pub fn list_photos(folder: &str) -> Result<Vec<PathBuf>> {
    let mut names: Vec<String> = std::fs::read_dir(folder)
        .map_err(|e| crate::t!("{folder} 를 못 읽음: {e}", "Could not read {folder}: {e}"))?
        .filter_map(|e| e.ok().map(|e| e.file_name().to_string_lossy().into_owned()))
        .filter(|n| !n.starts_with('.'))
        .collect();
    names.sort();
    let ext = |n: &String| ext_of(Path::new(n));
    let raws: Vec<&String> = names.iter().filter(|n| RAW_EXT.contains(&ext(n).as_str())).collect();
    if !raws.is_empty() {
        return Ok(raws.iter().map(|n| Path::new(folder).join(n)).collect());
    }
    let photos: Vec<&String> = names.iter().filter(|n| PHOTO_EXT.contains(&ext(n).as_str())).collect();
    let mut kinds: Vec<String> = photos.iter().map(|n| ext(n).replace("jpeg", "jpg").replace("tiff", "tif")).collect();
    kinds.sort();
    kinds.dedup();
    if kinds.len() > 1 {
        return Err(crate::t!(
            "한 폴더에 사진 형식이 섞여 있습니다({}): 한 가지만 두세요",
            "The folder has mixed photo formats ({}): keep only one",
            kinds.join(", ")
        ));
    }
    Ok(photos.iter().map(|n| Path::new(folder).join(n)).collect())
}

/// R'G'B' 실수(인터리브) 한 장 + 색 정보
pub struct Rgb {
    pub data: Vec<f32>,
    pub h: usize,
    pub w: usize,
    pub primaries: String,
    pub transfer: String,
    pub bits: u32,
}

/// PFM 을 흘려 읽음: 머리 세 줄 뒤 줄 단위로 바로 실수로(9K 한 장 = 560MB 를 통째로 받아 두지 않게)
fn read_pfm(r: &mut impl Read) -> Result<(Vec<f32>, usize, usize)> {
    let bad = || tr("PFM 이 아니거나 색 3개가 아님", "Not a PFM or not 3 colors").to_string();
    let mut head = Vec::new();
    let mut byte = [0u8];
    while head.iter().filter(|&&b| b == b'\n').count() < 3 {
        if head.len() > 256 || r.read(&mut byte).map_err(|e| e.to_string())? == 0 {
            return Err(bad());
        }
        head.push(byte[0]);
    }
    let text = std::str::from_utf8(&head).map_err(|_| bad())?;
    let mut lines = text.lines();
    if lines.next() != Some("PF") {
        return Err(bad());
    }
    let mut it = lines.next().ok_or_else(bad)?.split_whitespace().map(|v| v.parse::<usize>());
    let (w, h) = match (it.next(), it.next()) {
        (Some(Ok(w)), Some(Ok(h))) => (w, h),
        _ => return Err(bad()),
    };
    let little = lines.next().ok_or_else(bad)?.trim().parse::<f32>().map_err(|_| bad())? < 0.0;
    let mut out = vec![0f32; h * w * 3];
    let mut row = vec![0u8; w * 12];
    for y in (0..h).rev() {
        // PFM 은 아래 줄부터
        r.read_exact(&mut row).map_err(|_| bad())?;
        for (o, c) in out[y * w * 3..(y + 1) * w * 3].iter_mut().zip(row.chunks_exact(4)) {
            let b = [c[0], c[1], c[2], c[3]];
            *o = if little { f32::from_le_bytes(b) } else { f32::from_be_bytes(b) };
        }
    }
    Ok((out, h, w))
}

/// PFM(작은 끝, 아래 줄부터)을 줄마다 흘려 씀 — 장 크기 사본을 따로 안 만듦(큰 장은 사본 하나가 저장 일꾼마다 수백 MB)
pub(super) fn write_pfm(out: &mut impl Write, rgb: &[f32], h: usize, w: usize) -> std::io::Result<()> {
    out.write_all(format!("PF\n{w} {h}\n-1.0\n").as_bytes())?;
    let mut row = Vec::with_capacity(w * 12);
    for y in (0..h).rev() {
        row.clear();
        for v in &rgb[y * w * 3..(y + 1) * w * 3] {
            row.extend_from_slice(&v.to_le_bytes());
        }
        out.write_all(&row)?;
    }
    out.flush()
}

/// jxlinfo 글에서 읽은 것
struct JxlInfo {
    primaries: String,
    transfer: String,
    bits: u32,
    size: (usize, usize), // (폭, 높이)
    peak: Option<f64>,
}

fn jxl_info(path: &Path) -> Result<JxlInfo> {
    let text = String::from_utf8_lossy(&run(crate::command("jxlinfo").arg(path), "jxlinfo")?).into_owned();
    let prim = if text.contains("Rec.2100") || text.contains("2020") {
        "bt2020"
    } else if text.contains("P3") {
        "p3"
    } else {
        "bt709"
    };
    let transfer = if text.contains("PQ") {
        "pq"
    } else if text.contains("HLG") {
        "hlg"
    } else {
        "sdr"
    };
    let bits = number_before(&text, "-bit").unwrap_or(8.0) as u32;
    let size = first_size(&text).ok_or(tr("jxlinfo 에서 크기를 못 찾음", "Could not find the size in jxlinfo output"))?;
    let peak = text.split("Intensity target: ").nth(1).and_then(leading_number);
    Ok(JxlInfo { primaries: prim.into(), transfer: transfer.into(), bits, size, peak })
}

fn leading_number(s: &str) -> Option<f64> {
    let n: String = s.chars().take_while(|c| c.is_ascii_digit() || *c == '.').collect();
    n.parse().ok()
}

/// 글에서 처음 나오는 "<숫자>-bit" 의 숫자
fn number_before(text: &str, tag: &str) -> Option<f64> {
    let i = text.find(tag)?;
    let digits: String = text[..i].chars().rev().take_while(|c| c.is_ascii_digit()).collect();
    digits.chars().rev().collect::<String>().parse().ok()
}

/// 처음 나오는 "<숫자>x<숫자>"
fn first_size(text: &str) -> Option<(usize, usize)> {
    let b = text.as_bytes();
    for i in 0..b.len() {
        if b[i] == b'x' && i > 0 && b[i - 1].is_ascii_digit() && b.get(i + 1).is_some_and(|c| c.is_ascii_digit()) {
            let w: String = text[..i].chars().rev().take_while(|c| c.is_ascii_digit()).collect();
            let h: String = text[i + 1..].chars().take_while(|c| c.is_ascii_digit()).collect();
            return Some((w.chars().rev().collect::<String>().parse().ok()?, h.parse().ok()?));
        }
    }
    None
}

/// 색 표시: HEIC·AVIF 는 nclx, 그 밖엔 ICC 이름으로 짐작(media_in.icc_guess)
fn icc_guess(path: &Path) -> Result<(String, String)> {
    let out = run(
        crate::command("exiftool")
            .args(["-j", "-ICC_Profile:ProfileDescription", "-QuickTime:ColorPrimaries", "-QuickTime:TransferCharacteristics"])
            .arg(path),
        "exiftool",
    )?;
    let v: serde_json::Value = serde_json::from_slice(&out)
        .map_err(|e| crate::t!("exiftool 결과를 못 읽음: {e}", "Could not read exiftool output: {e}"))?;
    let tags = &v[0];
    let text = ["ProfileDescription", "ColorPrimaries", "TransferCharacteristics"]
        .iter()
        .map(|k| match &tags[*k] {
            serde_json::Value::Null => String::new(),
            serde_json::Value::String(s) => s.clone(),
            other => other.to_string(),
        })
        .collect::<Vec<_>>()
        .join(" ")
        .to_lowercase();
    let prim = if text.contains("2020") || text.contains("2100") {
        "bt2020"
    } else if text.contains("p3") {
        "p3"
    } else {
        "bt709"
    };
    let transfer = if text.contains("pq") || text.contains("2084") {
        "pq"
    } else if text.contains("hlg") || text.contains("b67") {
        "hlg"
    } else {
        "sdr"
    };
    Ok((prim.into(), transfer.into()))
}

fn png_cicp(path: &Path) -> Result<Option<(String, String)>> {
    let data = std::fs::read(path).map_err(|e| crate::t!("{} 를 못 읽음: {e}", "Could not read {}: {e}", path.display()))?;
    let mut pos = 8;
    while pos + 8 <= data.len() {
        let len = u32::from_be_bytes(data[pos..pos + 4].try_into().unwrap()) as usize;
        let kind = &data[pos + 4..pos + 8];
        if kind == b"cICP" && pos + 10 <= data.len() {
            let p = match data[pos + 8] {
                9 => "bt2020",
                12 => "p3",
                _ => "bt709",
            };
            let t = match data[pos + 9] {
                16 => "pq",
                18 => "hlg",
                _ => "sdr",
            };
            return Ok(Some((p.into(), t.into())));
        }
        if kind == b"IDAT" {
            return Ok(None);
        }
        pos += 12 + len;
    }
    Ok(None)
}

/// 정수 화소(인터리브, 채널 수 ch) → 앞 3채널 실수 0~1 (값 / (2^bits − 1), float32 계산)
fn to_float(px: impl Iterator<Item = u16>, ch: usize, bits: u32, n: usize) -> Vec<f32> {
    let top = ((1u32 << bits) - 1) as f32;
    let mut out = Vec::with_capacity(n * 3);
    for (i, v) in px.enumerate() {
        if i % ch < 3 {
            out.push(v as f32 / top);
        }
    }
    out
}

pub(super) fn read_tiff(path: &Path) -> Result<(Vec<f32>, usize, usize, u32)> {
    use tiff::decoder::{Decoder, DecodingResult};
    let bad = |e: tiff::TiffError| crate::t!("TIFF 를 못 읽음({}): {e}", "Could not read TIFF ({}): {e}", path.display());
    let f = std::fs::File::open(path).map_err(|e| crate::t!("{} 를 못 엶: {e}", "Could not open {}: {e}", path.display()))?;
    let mut d = Decoder::new(std::io::BufReader::new(f)).map_err(bad)?.with_limits(tiff::decoder::Limits::unlimited());
    let (w, h) = d.dimensions().map_err(bad)?;
    let (w, h) = (w as usize, h as usize);
    let ch = match d.colortype().map_err(bad)? {
        tiff::ColorType::RGB(_) => 3,
        tiff::ColorType::RGBA(_) => 4,
        other => {
            return Err(crate::t!(
                "RGB TIFF 만 됩니다({}: {other:?})",
                "Only RGB TIFF is supported ({}: {other:?})",
                path.display()
            ))
        }
    };
    Ok(match d.read_image().map_err(bad)? {
        DecodingResult::U16(v) => (to_float(v.into_iter(), ch, 16, w * h), h, w, 16),
        DecodingResult::U8(v) => (to_float(v.into_iter().map(u16::from), ch, 8, w * h), h, w, 8),
        _ => {
            return Err(crate::t!(
                "8·16비트 정수 TIFF 만 됩니다: {}",
                "Only 8- or 16-bit integer TIFF is supported: {}",
                path.display()
            ))
        }
    })
}

fn read_png(path: &Path) -> Result<(Vec<f32>, usize, usize, u32)> {
    let bad = |e: png::DecodingError| {
        crate::t!(
            "사진을 열 수 없습니다(파일이 망가졌거나 형식이 다름): {} ({e})",
            "Could not open photo (file is damaged or in another format): {} ({e})",
            path.display()
        )
    };
    let f = std::fs::File::open(path).map_err(|e| crate::t!("{} 를 못 엶: {e}", "Could not open {}: {e}", path.display()))?;
    let mut dec = png::Decoder::new(std::io::BufReader::new(f));
    dec.set_transformations(png::Transformations::EXPAND);
    let mut r = dec.read_info().map_err(bad)?;
    let mut buf = vec![0; r.output_buffer_size().ok_or(tr("PNG 가 너무 큽니다", "PNG is too large"))?];
    let info = r.next_frame(&mut buf).map_err(bad)?;
    let (w, h) = (info.width as usize, info.height as usize);
    let ch = match info.color_type {
        png::ColorType::Rgb => 3,
        png::ColorType::Rgba => 4,
        other => {
            return Err(crate::t!(
                "RGB PNG 만 됩니다({}: {other:?})",
                "Only RGB PNG is supported ({}: {other:?})",
                path.display()
            ))
        }
    };
    let bytes = &buf[..info.buffer_size()];
    Ok(if info.bit_depth == png::BitDepth::Sixteen {
        (to_float(bytes.chunks_exact(2).map(|c| u16::from_be_bytes([c[0], c[1]])), ch, 16, w * h), h, w, 16)
    } else {
        (to_float(bytes.iter().map(|&b| b as u16), ch, 8, w * h), h, w, 8)
    })
}

fn read_jpg(path: &Path) -> Result<(Vec<f32>, usize, usize, u32)> {
    let data = std::fs::read(path).map_err(|e| crate::t!("{} 를 못 읽음: {e}", "Could not read {}: {e}", path.display()))?;
    let opts = zune_jpeg::zune_core::options::DecoderOptions::default()
        .jpeg_set_out_colorspace(zune_jpeg::zune_core::colorspace::ColorSpace::RGB);
    let mut d = zune_jpeg::JpegDecoder::new_with_options(zune_jpeg::zune_core::bytestream::ZCursor::new(&data), opts);
    let px = d.decode().map_err(|e| {
        crate::t!(
            "사진을 열 수 없습니다(파일이 망가졌거나 형식이 다름): {} ({e:?})",
            "Could not open photo (file is damaged or in another format): {} ({e:?})",
            path.display()
        )
    })?;
    let (w, h) = d.dimensions().ok_or(tr("JPG 크기를 못 읽음", "Could not read JPG size"))?;
    Ok((to_float(px.into_iter().map(u16::from), 3, 8, w * h), h, w, 8))
}

/// HEIC·AVIF: 맥 sips 로 16비트 TIFF, 윈도우 heif-dec(libheif) 로 PNG 로 풀어서(색 정보는 원본에서)
fn read_via_tiff(path: &Path) -> Result<(Vec<f32>, usize, usize, u32)> {
    let ext = if cfg!(windows) { "png" } else { "tiff" };
    let tmp = std::env::temp_dir().join(format!(
        "vn_{}_{}.{ext}",
        std::process::id(),
        path.file_stem().unwrap_or_default().to_string_lossy()
    ));
    let r = if cfg!(windows) {
        run(crate::command("heif-dec").args(["--quiet"]).arg(path).arg(&tmp), "heif-dec").and_then(|_| read_png(&tmp))
    } else {
        run(crate::command("sips").args(["-s", "format", "tiff"]).arg(path).arg("--out").arg(&tmp), "sips")
            .and_then(|_| read_tiff(&tmp))
    };
    let _ = std::fs::remove_file(&tmp);
    r
}

/// 윈도우에서 다른 앱이 메모리를 많이 쓰면 djxl 이 가끔 실패("Failed to create image frame",
/// 파이프 쓰기 "Could not write to file: Invalid argument") → 잠깐 쉬고 다시.
fn read_djxl(path: &Path) -> Result<(Vec<f32>, usize, usize)> {
    const TRIES: u32 = 3;
    let mut last = String::new();
    for i in 0..TRIES {
        match read_djxl_once(path) {
            Ok(v) => return Ok(v),
            Err(e) => last = e,
        }
        if i + 1 < TRIES {
            eprintln!("{}", crate::t!("{last} — 다시 풀기 {}/{}", "{last}: decoding again {}/{}", i + 1, TRIES - 1));
            std::thread::sleep(std::time::Duration::from_secs(2 << i));
        }
    }
    Err(last)
}

fn read_djxl_once(path: &Path) -> Result<(Vec<f32>, usize, usize)> {
    let mut child = crate::command("djxl")
        .arg(path)
        .args(["-", "--output_format", "pfm", "--quiet"])
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| crate::t!("djxl 를 실행할 수 없습니다: {e}", "Could not run djxl: {e}"))?;
    let err_thread = crate::read_stderr(&mut child);
    let got = read_pfm(&mut child.stdout.take().unwrap());
    if got.is_err() {
        let _ = child.kill();
    }
    let st = child.wait().map_err(|e| e.to_string())?;
    let err = err_thread.join().unwrap_or_default();
    if !st.success() {
        return Err(crate::t!(
            "djxl 실패({}): {}",
            "djxl failed ({}): {}",
            path.display(),
            crate::tool_error_tail(&err, TOOL_ERROR_CHARS)
        ));
    }
    got
}

/// 화소만(R'G'B' 실수, h, w, 비트) — JXL 비트는 0(색 정보와 함께 jxlinfo 로만 앎)
fn read_pixels(path: &Path, ext: &str) -> Result<(Vec<f32>, usize, usize, u32)> {
    if !path.is_file() {
        return Err(crate::t!("사진이 없습니다: {}", "Photo not found: {}", path.display()));
    }
    Ok(match ext {
        "jxl" => {
            let (data, h, w) = read_djxl(path)?;
            (data, h, w, 0)
        }
        "heic" | "heif" | "avif" => read_via_tiff(path)?,
        "tif" | "tiff" => read_tiff(path)?,
        "png" => read_png(path)?,
        "jpg" | "jpeg" => read_jpg(path)?,
        _ => return Err(crate::t!("지원 안 하는 사진 형식: .{ext}", "Unsupported photo format: .{ext}")),
    })
}

/// media_in.read_image: (R'G'B' 실수, 색 정보)
pub fn read_image(path: &Path) -> Result<Rgb> {
    let ext = ext_of(path);
    if ext == "jxl" {
        let JxlInfo { primaries, transfer, bits, .. } = jxl_info(path)?;
        let (data, h, w, _) = read_pixels(path, &ext)?;
        return Ok(Rgb { data, h, w, primaries, transfer, bits });
    }
    let (data, h, w, bits) = read_pixels(path, &ext)?;
    let tag = if ext == "png" { png_cicp(path)? } else { None };
    let (primaries, transfer) = match tag {
        Some(t) => t,
        None => icc_guess(path)?,
    };
    Ok(Rgb { data, h, w, primaries, transfer, bits })
}

/// 사진의 Y·Cb·Cr 행렬 = 색 상자 따라
pub fn matrix_of(primaries: &str) -> &'static str {
    if primaries == "bt2020" {
        "bt2020"
    } else {
        "bt709"
    }
}

fn out_format(ext: &str) -> &'static str {
    match ext {
        "jxl" => "jxl",
        "tif" | "tiff" => "tiff",
        "png" => "png",
        "jpg" | "jpeg" => "jpg",
        "heic" => "heic",
        _ => "avif",
    }
}

pub struct PhotoSource {
    pub files: Vec<PathBuf>,
    pub raw: bool,
    pub info: MediaInfo,
}

impl PhotoSource {
    pub fn open(folder: &str) -> Result<Self> {
        Self::open_known(folder, None)
    }

    /// known = 본 프로세스가 연 정보(장 수가 같으면 첫 장을 다시 풀지 않음)
    pub fn open_known(folder: &str, known: Option<MediaInfo>) -> Result<Self> {
        let files = planned_photos(folder).map_or_else(|| list_photos(folder), Ok)?;
        if let Some(info) = known.filter(|i| i.frames == files.len()) {
            let raw = files.first().is_some_and(|f| RAW_EXT.contains(&ext_of(f).as_str()));
            return Ok(PhotoSource { files, raw, info });
        }
        // 미리 정한 목록(깜빡임 한 번 더 바로바로 고치기)은 다 쓴 장이 지워져 있음 → 남은 첫 장으로 잼
        let first = files
            .iter()
            .find(|f| f.is_file())
            .ok_or_else(|| crate::t!("사진이 없습니다: {folder}", "No photos found: {folder}"))?
            .clone();
        let raw = RAW_EXT.contains(&ext_of(&first).as_str());
        let ext = ext_of(&first);
        let (w, h, primaries, transfer, bits, peak) = if raw {
            let (h, w) = engine::raw_size(&first)?;
            (w, h, "bt2020".to_string(), "pq".to_string(), 16, None)
        } else if ext == "jxl" {
            let JxlInfo { primaries: p, transfer: t, bits, size: (w, h), peak } = jxl_info(&first)?;
            let peak = if t == "pq" { peak.map(|v| v as u32) } else { None };
            (w, h, p, t, bits, peak)
        } else {
            let r = read_image(&first)?;
            (r.w, r.h, r.primaries, r.transfer, r.bits, None)
        };
        let matrix = matrix_of(&primaries).to_string();
        let info = MediaInfo {
            width: w,
            height: h,
            fps: 30.0,
            fps_str: FPS.into(),
            frames: files.len(),
            bits,
            primaries,
            transfer,
            matrix,
            full_range: true,
            kind: if raw { "raw" } else { "photo" }.into(),
            format: if raw { "tiff".into() } else { out_format(&ext).into() },
            peak,
            untagged: Vec::new(),
        };
        Ok(PhotoSource { files, raw, info })
    }

    /// k 장 → 엔진 장(Y·Cb·Cr). small = 분석용으로 줄여서
    pub fn image(&self, k: usize, small: bool) -> Result<Image> {
        self.image_w(k, if small { SMALL_WIDTH } else { 0 })
    }

    /// image 와 같고 width > 0 이면 폭이 그 언저리가 되게 줄여서(크기는 안 따짐)
    pub fn image_w(&self, k: usize, width: i32) -> Result<Image> {
        let path = &self.files[k];
        if self.raw {
            return engine::raw_image(path, width);
        }
        // 색 정보는 첫 장 것(open)을 씀 → 장마다 jxlinfo·exiftool 을 다시 띄우지 않음
        let (data, h, w, _) = read_pixels(path, &ext_of(path))?;
        if width == 0 && (h, w) != (self.info.height, self.info.width) {
            return Err(crate::t!(
                "사진 크기가 다릅니다({} {}×{}): 한 묶음은 같은 크기여야 합니다",
                "Photo size differs ({} {}×{}): all photos in a sequence must be the same size",
                path.file_name().unwrap_or_default().to_string_lossy(),
                w,
                h
            ));
        }
        Image::from_rgb(&data, h, w, width, &self.info.matrix)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn text_helpers() {
        assert_eq!(first_size("JPEG XL image, 9126x5133, lossy, 16-bit RGB"), Some((9126, 5133)));
        assert_eq!(number_before("lossy, 16-bit RGB", "-bit"), Some(16.0));
        assert_eq!(leading_number("1000.000000 nits"), Some(1000.0));
    }

    #[test]
    fn pfm_round_trip() {
        let v: Vec<f32> = (0..12).map(|i| i as f32 * 0.5).collect();
        let mut b = Vec::new();
        write_pfm(&mut b, &v, 2, 2).unwrap();
        let (back, h, w) = read_pfm(&mut &b[..]).unwrap();
        assert_eq!((h, w), (2, 2));
        assert_eq!(back, v);
    }

    #[test]
    fn pfm_bad_input() {
        for b in [&b"P6\n2 2\n-1\n"[..], b"PF\nx 2\n-1\n", b"PF\n2 2\nabc\n", b"PF\n2 2\n-1\n\0\0\0\0", b"PF\n"] {
            assert!(read_pfm(&mut &b[..]).is_err(), "{}", String::from_utf8_lossy(b));
        }
    }
}
