//! 사진 저장: 형식·색·비트 고르기와 형식별 쓰기
use std::path::Path;
use std::process::Stdio;

use tiff::tags::Tag;

use crate::engine::{self, Result};
use crate::lang::tr;
use crate::media::{ff_matrix, ff_primaries, ff_transfer, MediaInfo};

use super::exif::copy_exif;
use super::read::write_pfm;
use super::run;

/// 저장 설정(media_out.decide_output 의 사진 부분): 원본 따라 + 사용자 형식
pub struct OutSettings {
    pub target: String,
    pub primaries: String,
    pub transfer: String,
    pub bits: u32,
    pub q: Quality,
}

/// 형식별 저장 화질 손잡이(jobs.SAVE_KEYS + jxl_effort) — 값은 설정에서(from_settings)
pub struct Quality {
    pub jxl_effort: i32,
    pub jxl_distance: f64,
    pub jpg: u8,
    pub heic: u32,
    pub avif_crf: u32,
    pub avif_speed: u32,
}

impl Quality {
    pub fn from_settings(s: &engine::Settings) -> Self {
        Quality {
            jxl_effort: s.num("jxl_effort") as i32,
            jxl_distance: s.num("jxl_distance"),
            jpg: s.num("jpg_quality") as u8,
            heic: s.num("heic_quality") as u32,
            avif_crf: s.num("avif_crf") as u32,
            avif_speed: s.num("avif_speed") as u32,
        }
    }
}

/// 사진 저장 고르기(--format·--photo-color·--photo-tone·--photo-bits): 빈 칸 = 원본 따라 자동
#[derive(Clone, Default, Debug, PartialEq)]
pub struct Target {
    pub format: Option<String>,
    pub primaries: Option<String>,
    pub transfer: Option<String>,
    pub bits: Option<u32>,
}

/// 형식이 담을 수 있는 비트(첫째 = 자동 기본)
fn format_bits(target: &str) -> Result<&'static [u32]> {
    Ok(match target {
        "tiff" | "png" | "jxl" => &[16, 8],
        "avif" | "heic" => &[10, 8],
        "jpg" => &[8],
        other => return Err(crate::t!("지원 안 하는 사진 형식: {other}", "Unsupported photo format: {other}")),
    })
}

pub fn output_settings(info: &MediaInfo, t: &Target, q: Quality) -> Result<(OutSettings, Vec<String>)> {
    let target = t.format.clone().unwrap_or_else(|| info.format.clone());
    let allowed = format_bits(&target)?;
    if let Some(p) = t.primaries.as_deref().filter(|p| !["bt709", "p3", "bt2020"].contains(p)) {
        return Err(crate::t!("사진 색은 bt709·p3·bt2020 중 하나입니다: {p}", "Photo color must be bt709, p3 or bt2020: {p}"));
    }
    if let Some(v) = t.transfer.as_deref().filter(|v| !["sdr", "pq", "hlg"].contains(v)) {
        return Err(crate::t!("사진 밝기는 sdr·pq·hlg 중 하나입니다: {v}", "Photo brightness must be sdr, pq or hlg: {v}"));
    }
    if let Some(b) = t.bits.filter(|b| !allowed.contains(b)) {
        return Err(crate::t!(
            "{}는 {}비트로 저장할 수 없습니다({}비트만)",
            "{} cannot be saved in {} bit (only {} bit)",
            target.to_uppercase(),
            b,
            allowed.iter().map(u32::to_string).collect::<Vec<_>>().join("·")
        ));
    }
    if target == "jpg" && t.transfer.as_deref().is_some_and(|v| v != "sdr") {
        return Err(tr(
            "JPG 는 HDR 을 못 담습니다: 밝기를 일반으로 고르거나 다른 형식을 쓰세요",
            "JPG cannot hold HDR: choose SDR or another format",
        )
        .into());
    }
    let mut notes = Vec::new();
    let mut primaries = t.primaries.clone().unwrap_or_else(|| info.primaries.clone());
    let mut transfer = t.transfer.clone().unwrap_or_else(|| info.transfer.clone());
    if target == "jpg" && transfer != "sdr" {
        notes.push(
            tr(
                "HDR이 사라집니다: 이 형식은 일반 밝기만 담아서 일반 밝기로 바꿔 저장합니다.",
                "HDR will be lost: this format only holds SDR, so it is saved as SDR.",
            )
            .to_string(),
        );
        transfer = "sdr".into();
    }
    if target == "jpg" && primaries == "bt2020" && t.primaries.is_none() {
        notes.push(
            tr(
                "JPG에서 아주 넓은 색(Rec.2020)을 제대로 보여 주는 곳이 드물어 넓은 색(P3)으로 저장합니다.",
                "Few viewers show very wide color (Rec.2020) correctly in JPG, so it is saved in wide color (P3).",
            )
            .to_string(),
        );
        primaries = "p3".into();
    }
    let bits = t.bits.unwrap_or(allowed[0]);
    if transfer != "sdr" && bits < 10 {
        return Err(tr(
            "HDR 은 10비트 이상이 필요합니다: 8비트로 저장하려면 밝기를 일반(SDR)으로 고르세요",
            "HDR needs 10 bit or more: choose SDR to save in 8 bit",
        )
        .into());
    }
    if info.bits < bits && t.bits.is_none() && !matches!(target.as_str(), "tiff" | "png" | "jxl") {
        notes.push(crate::t!(
            "원본은 {}비트지만 {bits}비트로 저장합니다(손해 없음).",
            "The source is {} bit but is saved in {bits} bit (no loss).",
            info.bits
        ));
    }
    if info.transfer != "sdr" && transfer == "sdr" && target != "jpg" {
        notes.push(
            tr(
                "HDR 원본을 일반 밝기로 바꿔 저장합니다(밝은 곳은 눌러 담음).",
                "The HDR source is saved as SDR (bright areas are compressed).",
            )
            .to_string(),
        );
    }
    if info.transfer == "sdr" && transfer != "sdr" {
        notes.push(
            tr(
                "일반 밝기 원본을 HDR 로 저장합니다: 흰색 = 203nit, 더 밝아지지는 않습니다.",
                "The SDR source is saved as HDR: white = 203 nits, it does not get brighter.",
            )
            .to_string(),
        );
    }
    Ok((OutSettings { target, primaries, transfer, bits, q }, notes))
}

pub fn out_ext(target: &str) -> &'static str {
    match target {
        "jxl" => ".jxl",
        "tiff" => ".tif",
        "png" => ".png",
        "jpg" => ".jpg",
        "heic" => ".heic",
        _ => ".avif",
    }
}

fn icc_bytes(primaries: &str, transfer: &str) -> Result<Vec<u8>> {
    // SDR 셋은 맥 /System/Library/ColorSync/Profiles 의 sRGB Profile·Display P3·ITU-2020 을 그대로 복사한 것(윈도우엔 그 폴더가 없음)
    let b: &[u8] = match (primaries, transfer) {
        ("bt2020", "pq") => include_bytes!("../../../lab/icc/bt2020_pq.icc"),
        ("bt2020", "hlg") => include_bytes!("../../../lab/icc/bt2020_hlg.icc"),
        ("p3", "pq") => include_bytes!("../../../lab/icc/p3_pq.icc"),
        ("p3", "hlg") => include_bytes!("../../../lab/icc/p3_hlg.icc"),
        ("bt709", "sdr") => include_bytes!("../../../lab/icc/bt709_sdr.icc"),
        ("p3", "sdr") => include_bytes!("../../../lab/icc/p3_sdr.icc"),
        ("bt2020", "sdr") => include_bytes!("../../../lab/icc/bt2020_sdr.icc"),
        _ => return Err(crate::t!("ICC 없음: {primaries}/{transfer}", "No ICC profile: {primaries}/{transfer}")),
    };
    Ok(b.to_vec())
}

const TIFF_STRIP_ROWS: usize = 64;
const TIFF_THREADS: usize = 4; // 저장 일꾼 여럿이 같이 돌아 이보다 늘리면 오히려 느려짐

/// 띠 하나: 줄마다 옆 화소 차이(가로 예측, 첫 화소는 그대로) → 낮은 바이트 먼저 → 빠른 Deflate(zlib)
fn tiff_strip<T: Copy + Into<u16>>(rows: &[T], w: usize, wide: bool) -> Vec<u8> {
    use std::io::Write as _;
    let rs = w * 3;
    let mut raw = Vec::with_capacity(rows.len() * if wide { 2 } else { 1 });
    for row in rows.chunks_exact(rs) {
        for (i, &v) in row.iter().enumerate() {
            let d = if i < 3 { v.into() } else { v.into().wrapping_sub(row[i - 3].into()) };
            if wide {
                raw.extend_from_slice(&d.to_le_bytes());
            } else {
                raw.push(d as u8);
            }
        }
    }
    let mut z = flate2::write::ZlibEncoder::new(Vec::with_capacity(raw.len() / 2), flate2::Compression::fast());
    z.write_all(&raw).expect("메모리에 압축");
    z.finish().expect("메모리에 압축")
}

/// 16·8비트 RGB TIFF(Deflate 빠르게 + 가로 예측). 띠(64줄)마다 따로 압축해 여러 스레드로:
/// tiff 크레이트는 한 스레드로만 압축해 큰 장 저장이 느림. 다시 읽으면 화소 같음.
fn tiff_strips(px: &[u16], h: usize, w: usize, bits: u32) -> Vec<Vec<u8>> {
    let wide = bits == 16;
    let px8: Vec<u8> = if wide { Vec::new() } else { px.iter().map(|&v| v as u8).collect() };
    let n = h.div_ceil(TIFF_STRIP_ROWS);
    let per = TIFF_STRIP_ROWS * w * 3;
    {
        let next = std::sync::atomic::AtomicUsize::new(0);
        let out = std::sync::Mutex::new(vec![Vec::new(); n]);
        std::thread::scope(|sc| {
            for _ in 0..TIFF_THREADS.min(n) {
                sc.spawn(|| loop {
                    let i = next.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
                    if i >= n {
                        break;
                    }
                    let (a, b) = (i * per, ((i + 1) * per).min(h * w * 3));
                    let z = if wide { tiff_strip(&px[a..b], w, true) } else { tiff_strip(&px8[a..b], w, false) };
                    out.lock().unwrap()[i] = z;
                });
            }
        });
        out.into_inner().unwrap()
    }
}

pub(super) fn write_tiff(path: &Path, px: &[u16], h: usize, w: usize, bits: u32, icc: &[u8]) -> Result<()> {
    use tiff::encoder::{Rational, TiffEncoder};
    use tiff::tags::ResolutionUnit;
    let bad = |e: tiff::TiffError| crate::t!("TIFF 저장 실패({}): {e}", "Could not save TIFF ({}): {e}", path.display());
    let wide = bits == 16;
    let strips = tiff_strips(px, h, w, bits);
    let n = strips.len();
    let f =
        std::fs::File::create(path).map_err(|e| crate::t!("{} 를 못 만듦: {e}", "Could not create {}: {e}", path.display()))?;
    let mut enc = TiffEncoder::new(std::io::BufWriter::new(f)).map_err(bad)?;
    let mut dir = enc.image_directory().map_err(bad)?;
    let (mut offs, mut counts) = (Vec::with_capacity(n), Vec::with_capacity(n));
    for z in &strips {
        let off = dir.write_data(&z[..]).map_err(bad)?;
        offs.push(u32::try_from(off).map_err(|_| tr("TIFF 가 4GB 를 넘습니다", "TIFF is larger than 4GB").to_string())?);
        counts.push(z.len() as u32);
    }
    let b = if wide { 16u16 } else { 8 };
    const ICC_TAG: u16 = 34675;
    dir.write_tag(Tag::ImageWidth, w as u32).map_err(bad)?;
    dir.write_tag(Tag::ImageLength, h as u32).map_err(bad)?;
    dir.write_tag(Tag::BitsPerSample, &[b, b, b][..]).map_err(bad)?;
    dir.write_tag(Tag::Compression, 8u16).map_err(bad)?; // Deflate(zlib)
    dir.write_tag(Tag::Predictor, 2u16).map_err(bad)?; // 가로 예측
    dir.write_tag(Tag::PhotometricInterpretation, 2u16).map_err(bad)?; // RGB
    dir.write_tag(Tag::RowsPerStrip, TIFF_STRIP_ROWS as u32).map_err(bad)?;
    dir.write_tag(Tag::SamplesPerPixel, 3u16).map_err(bad)?;
    dir.write_tag(Tag::XResolution, Rational { n: 1, d: 1 }).map_err(bad)?;
    dir.write_tag(Tag::YResolution, Rational { n: 1, d: 1 }).map_err(bad)?;
    dir.write_tag(Tag::ResolutionUnit, ResolutionUnit::None.to_u16()).map_err(bad)?;
    dir.write_tag(Tag::SampleFormat, &[1u16, 1, 1][..]).map_err(bad)?; // 부호 없는 정수
    dir.write_tag(Tag::StripOffsets, &offs[..]).map_err(bad)?;
    dir.write_tag(Tag::StripByteCounts, &counts[..]).map_err(bad)?;
    dir.write_tag(Tag::Unknown(ICC_TAG), icc).map_err(bad)?;
    dir.finish().map_err(bad)
}

/// TIFF + 촬영 정보를 한 번에 씀: 같은 비트·ICC 의 1×1 TIFF 에 exiftool 로 촬영 정보를 넣고(작아서 금방), 그 파일 그대로 뒤에
/// 큰 그림 띠를 붙인 뒤 첫 목록(IFD0)만 새로 써 크기·띠 자리를 바꿈. 촬영 정보 값은 작은 파일 자리 그대로라 오프셋이 안 바뀜(제조사 메모 포함).
/// 큰 TIFF 를 쓴 뒤 exiftool 이 통째로 다시 쓰는 것보다 빠름. 작은 파일 모양을 못 알아보면 false(그림만 따로 쓰는 길로)
fn write_tiff_exif(path: &Path, px: &[u16], h: usize, w: usize, bits: u32, icc: &[u8], from: &Path) -> Result<bool> {
    let t = small_tiff_with_exif(path, bits, icc, from)?;
    let Some((keep, next)) = ifd0_without_size(&t) else { return Ok(false) };
    let out = with_big_strips(t, keep, next, px, h, w, bits)?;
    crate::prof::time("저장: TIFF 쓰기", || std::fs::write(path, &out))
        .map_err(|e| crate::t!("{} 를 못 씀: {e}", "Could not write {}: {e}", path.display()))?;
    Ok(true)
}

/// 촬영 정보를 넣은 1×1 TIFF 의 바이트(임시 파일은 지움)
fn small_tiff_with_exif(path: &Path, bits: u32, icc: &[u8], from: &Path) -> Result<Vec<u8>> {
    let small = path.with_extension("exif.tif");
    write_tiff(&small, &[0; 3], 1, 1, bits, icc)?;
    let copied = crate::prof::time("저장: 촬영 정보 복사", || copy_exif(from, &small));
    let t = std::fs::read(&small).map_err(|e| format!("{}: {e}", small.display()));
    let _ = std::fs::remove_file(&small);
    copied?;
    t
}

/// TIFF 항목 하나(12바이트: 태그·형식·개수·값)
type IfdEntry = (u16, [u8; 12]);

/// 크기·띠 태그(새로 씀)
const SIZE_TAGS: [Tag; 5] = [Tag::ImageWidth, Tag::ImageLength, Tag::StripOffsets, Tag::RowsPerStrip, Tag::StripByteCounts];

/// 리틀 엔디언 TIFF 의 첫 목록에서 크기·띠 항목을 뺀 것(12바이트 그대로: 값이 밖에 있으면 작은 파일 자리를 가리킴) + 다음 목록 자리
fn ifd0_without_size(t: &[u8]) -> Option<(Vec<IfdEntry>, u32)> {
    let u16at = |i: usize| t.get(i..i + 2).map(|b| u16::from_le_bytes([b[0], b[1]]));
    let u32at = |i: usize| t.get(i..i + 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]));
    if t.get(..4) != Some(b"II*\0") {
        return None;
    }
    let ifd = u32at(4)? as usize;
    let n = usize::from(u16at(ifd)?);
    let next = u32at(ifd + 2 + n * 12)?;
    let size: Vec<u16> = SIZE_TAGS.iter().map(|t| t.to_u16()).collect();
    let keep = (0..n)
        .map(|k| {
            let e = ifd + 2 + k * 12;
            (u16at(e).unwrap(), t[e..e + 12].try_into().unwrap())
        })
        .filter(|(tag, _)| !size.contains(tag))
        .collect();
    Some((keep, next))
}

/// 작은 TIFF 뒤에 큰 그림 띠를 붙이고 크기·띠 항목을 더한 첫 목록을 새로 씀(머리가 새 목록을 가리킴)
fn with_big_strips(
    mut out: Vec<u8>,
    mut keep: Vec<IfdEntry>,
    next: u32,
    px: &[u16],
    h: usize,
    w: usize,
    bits: u32,
) -> Result<Vec<u8>> {
    let too_big = || tr("TIFF 가 4GB 를 넘습니다", "TIFF is larger than 4GB").to_string();
    // TIFF 값 자리는 짝수 바이트에서 시작
    let align = |out: &mut Vec<u8>| {
        if out.len() % 2 == 1 {
            out.push(0)
        }
    };
    let (offs, counts) = append_strips(&mut out, px, h, w, bits)?;
    // 값이 하나면 항목 안에, 여럿이면 밖에 적고 그 자리를
    let place = |v: &[u32], out: &mut Vec<u8>| -> u32 {
        if v.len() == 1 {
            return v[0];
        }
        align(out);
        let at = out.len() as u32;
        v.iter().for_each(|x| out.extend_from_slice(&x.to_le_bytes()));
        at
    };
    let so = place(&offs, &mut out);
    let sc = place(&counts, &mut out);
    keep.extend([
        long_entry(Tag::ImageWidth, 1, w as u32),
        long_entry(Tag::ImageLength, 1, h as u32),
        long_entry(Tag::StripOffsets, offs.len() as u32, so),
        long_entry(Tag::RowsPerStrip, 1, TIFF_STRIP_ROWS as u32),
        long_entry(Tag::StripByteCounts, counts.len() as u32, sc),
    ]);
    keep.sort_by_key(|(tag, _)| *tag);
    align(&mut out);
    let at = u32::try_from(out.len()).map_err(|_| too_big())?;
    out.extend_from_slice(&(keep.len() as u16).to_le_bytes());
    keep.iter().for_each(|(_, e)| out.extend_from_slice(e));
    out.extend_from_slice(&next.to_le_bytes());
    out[4..8].copy_from_slice(&at.to_le_bytes());
    Ok(out)
}

/// 압축한 그림 띠를 짝수 자리마다 붙임 → (띠 자리들, 띠 크기들)
fn append_strips(out: &mut Vec<u8>, px: &[u16], h: usize, w: usize, bits: u32) -> Result<(Vec<u32>, Vec<u32>)> {
    let strips = crate::prof::time("저장: TIFF 압축", || tiff_strips(px, h, w, bits));
    let mut offs = Vec::with_capacity(strips.len());
    for z in &strips {
        if out.len() % 2 == 1 {
            out.push(0);
        }
        offs.push(u32::try_from(out.len()).map_err(|_| tr("TIFF 가 4GB 를 넘습니다", "TIFF is larger than 4GB").to_string())?);
        out.extend_from_slice(z);
    }
    Ok((offs, strips.iter().map(|z| z.len() as u32).collect()))
}

/// LONG(32비트) 형식 항목
fn long_entry(tag: Tag, count: u32, value: u32) -> IfdEntry {
    const LONG: u16 = 4;
    let tag = tag.to_u16();
    let mut e = [0u8; 12];
    e[..2].copy_from_slice(&tag.to_le_bytes());
    e[2..4].copy_from_slice(&LONG.to_le_bytes());
    e[4..8].copy_from_slice(&count.to_le_bytes());
    e[8..].copy_from_slice(&value.to_le_bytes());
    (tag, e)
}

fn write_png(path: &Path, px: &[u16], h: usize, w: usize, bits: u32, chunks: &[([u8; 4], Vec<u8>)]) -> Result<()> {
    let bad = |e: png::EncodingError| crate::t!("PNG 저장 실패({}): {e}", "Could not save PNG ({}): {e}", path.display());
    let f =
        std::fs::File::create(path).map_err(|e| crate::t!("{} 를 못 만듦: {e}", "Could not create {}: {e}", path.display()))?;
    let mut enc = png::Encoder::new(std::io::BufWriter::new(f), w as u32, h as u32);
    enc.set_color(png::ColorType::Rgb);
    enc.set_depth(if bits == 16 { png::BitDepth::Sixteen } else { png::BitDepth::Eight });
    let mut wr = enc.write_header().map_err(bad)?;
    for (kind, data) in chunks {
        wr.write_chunk(png::chunk::ChunkType(*kind), data).map_err(bad)?;
    }
    let bytes: Vec<u8> =
        if bits == 16 { px.iter().flat_map(|v| v.to_be_bytes()).collect() } else { px.iter().map(|&v| v as u8).collect() };
    wr.write_image_data(&bytes).map_err(bad)?;
    wr.finish().map_err(bad)
}

fn write_jpg(path: &Path, px: &[u16], h: usize, w: usize, quality: u8, icc: &[u8]) -> Result<()> {
    let px8: Vec<u8> = px.iter().map(|&v| v as u8).collect();
    let mut enc =
        jpeg_encoder::Encoder::new_file(path, quality).map_err(|e| crate::t!("JPG 저장 실패: {e}", "Could not save JPG: {e}"))?;
    enc.add_icc_profile(icc).map_err(|e| crate::t!("JPG 저장 실패: {e}", "Could not save JPG: {e}"))?;
    enc.encode(&px8, w as u16, h as u16, jpeg_encoder::ColorType::Rgb)
        .map_err(|e| crate::t!("JPG 저장 실패: {e}", "Could not save JPG: {e}"))
}

/// 색 이름 → CICP 번호(ITU-T H.273)
fn cicp_primaries(p: &str) -> u8 {
    match p {
        "bt2020" => 9,
        "p3" => 12,
        _ => 1,
    }
}

fn cicp_transfer(t: &str) -> u8 {
    match t {
        "pq" => 16,
        "hlg" => 18,
        _ => 1,
    }
}

/// 시험용: 1 이면 TIFF 를 먼저 쓰고 촬영 정보는 exiftool 로 따로(촬영 정보를 같이 쓰는 길과 비교)
const TIFF_EXIF_AFTER_ENV: &str = "VN_TIFF_EXIF_AFTER";

fn jxl_space(p: &str, t: &str) -> Result<&'static str> {
    Ok(match (p, t) {
        ("bt709", "sdr") => "RGB_D65_SRG_Rel_SRG",
        ("p3", "sdr") => "RGB_D65_DCI_Rel_SRG",
        ("bt2020", "sdr") => "RGB_D65_202_Rel_709",
        ("bt2020", "pq") => "RGB_D65_202_Rel_PeQ",
        ("bt2020", "hlg") => "RGB_D65_202_Rel_HLG",
        ("p3", "pq") => "RGB_D65_DCI_Rel_PeQ",
        ("p3", "hlg") => "RGB_D65_DCI_Rel_HLG",
        _ => return Err(crate::t!("JXL 색 공간 없음: {p}/{t}", "No JXL color space: {p}/{t}")),
    })
}

/// media_out.write_image + 촬영 정보 복사. src = 원본 (밝기 방식, 색 상자): 저장 설정과 다르면(HDR → JPG 등) 화소도 바꿈.
#[allow(clippy::too_many_arguments)]
pub fn write_image(
    path: &Path,
    rgb: &[f32],
    h: usize,
    w: usize,
    s: &OutSettings,
    src: (&str, &str),
    peak: Option<u32>,
    exif_from: Option<&Path>,
    dither: f64,
    seed: u64,
) -> Result<()> {
    let rgb = &in_target(rgb, src, s, peak)?[..];
    let f = Frame { rgb, h, w, dither, seed };
    match s.target.as_str() {
        // 앱 안(libjxl): cjxl 과 같은 파일, 메모리가 훨씬 적음
        "jxl" if engine::jxl_available() => crate::prof::time("저장: JXL 압축·쓰기", || {
            let peak = if s.transfer == "pq" { peak.map(|p| p.max(203)) } else { None };
            engine::jxl_save(path, rgb, h, w, s.bits, s.q.jxl_effort as u32, s.q.jxl_distance, peak, &s.primaries, &s.transfer)
        })?,
        "jxl" => save_cjxl(path, &f, s, peak)?,
        "tiff" => {
            if save_tiff(path, &f, s, exif_from)? {
                return Ok(()); // 촬영 정보까지 들어감
            }
        }
        "png" => {
            let mut chunks = vec![(*b"cICP", vec![cicp_primaries(&s.primaries), cicp_transfer(&s.transfer), 0, 1])];
            if let Some(p) = peak {
                let v = (p * 10000).to_be_bytes();
                chunks.push((*b"cLLi", [v, v].concat()));
            }
            write_png(path, &f.ints(s.bits)?, h, w, s.bits, &chunks)?
        }
        "jpg" => write_jpg(path, &f.ints(8)?, h, w, s.q.jpg, &icc_bytes(&s.primaries, &s.transfer)?)?,
        "heic" if cfg!(windows) => save_heif_enc(path, &f, s, peak)?,
        "heic" => save_sips(path, &f, s)?,
        "avif" => save_avif(path, &f, s)?,
        other => return Err(crate::t!("지원 안 하는 사진 형식: {other}", "Unsupported photo format: {other}")),
    }
    // 영상에서 뽑은 장은 촬영 정보가 없음
    if let Some(from) = exif_from {
        crate::prof::time("저장: 촬영 정보 복사", || copy_exif(from, path))?;
    }
    Ok(())
}

/// 원본 쪽 밝기 방식·색(src)이 저장 쪽과 다르면 바꾼 사본, 같으면 그대로
fn in_target<'a>(rgb: &'a [f32], src: (&str, &str), s: &OutSettings, peak: Option<u32>) -> Result<std::borrow::Cow<'a, [f32]>> {
    if src == (s.transfer.as_str(), s.primaries.as_str()) {
        return Ok(std::borrow::Cow::Borrowed(rgb));
    }
    let mut v = rgb.to_vec();
    engine::convert_rgb(&mut v, src, (&s.transfer, &s.primaries), peak.map_or(1000.0, f64::from))?;
    Ok(std::borrow::Cow::Owned(v))
}

/// 저장할 장: 저장 쪽 밝기 방식·색의 R'G'B' 실수 + 정수로 바꿀 때 디더
struct Frame<'a> {
    rgb: &'a [f32],
    h: usize,
    w: usize,
    dither: f64,
    seed: u64,
}

impl Frame<'_> {
    fn ints(&self, bits: u32) -> Result<Vec<u16>> {
        crate::prof::time("저장: 정수로 바꾸기", || engine::quantize_rgb(self.rgb, bits, self.dither, self.seed))
    }
}

/// cjxl 로 JXL(앱 안 libjxl 이 없을 때): PFM 을 입력으로 흘려 넣음
fn save_cjxl(path: &Path, f: &Frame, s: &OutSettings, peak: Option<u32>) -> Result<()> {
    let mut cmd = crate::command("cjxl");
    cmd.arg("-").arg(path);
    if s.transfer == "pq" {
        if let Some(p) = peak {
            cmd.arg(format!("--intensity_target={}", p.max(203)));
        }
    }
    cmd.args([
        "-d",
        &s.q.jxl_distance.to_string(),
        "--quiet",
        &format!("--override_bitdepth={}", s.bits),
        "-e",
        &s.q.jxl_effort.to_string(),
        "-x",
        &format!("color_space={}", jxl_space(&s.primaries, &s.transfer)?),
    ]);
    let mut child = cmd
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| crate::t!("cjxl 를 실행할 수 없습니다: {e}", "Could not run cjxl: {e}"))?;
    let err = crate::read_stderr(&mut child);
    let wrote =
        write_pfm(&mut child.stdin.take().ok_or(tr("cjxl 입력 연결 실패", "Could not connect cjxl input"))?, f.rgb, f.h, f.w);
    let st = child.wait().map_err(|e| e.to_string())?;
    let err = err.join().unwrap_or_default();
    if !st.success() || wrote.is_err() {
        return Err(crate::t!("cjxl 실패: {}", "cjxl failed: {}", String::from_utf8_lossy(&err)));
    }
    Ok(())
}

/// TIFF: 촬영 정보를 같이 쓸 수 있으면 한 번에(→ true), 아니면 그림만(→ false, 촬영 정보는 부른 쪽이 따로)
fn save_tiff(path: &Path, f: &Frame, s: &OutSettings, exif_from: Option<&Path>) -> Result<bool> {
    let px = f.ints(s.bits)?;
    let icc = icc_bytes(&s.primaries, &s.transfer)?;
    if let Some(from) = exif_from.filter(|_| std::env::var(TIFF_EXIF_AFTER_ENV).as_deref() != Ok("1")) {
        if write_tiff_exif(path, &px, f.h, f.w, s.bits, &icc, from)? {
            return Ok(true);
        }
    }
    crate::prof::time("저장: TIFF 압축·쓰기", || write_tiff(path, &px, f.h, f.w, s.bits, &icc))?;
    Ok(false)
}

/// 윈도우 HEIC: heif-enc(libheif + x265)로 PNG → HEIC, 색은 nclx 로(색 상자·밝기 방식·행렬, 전 범위)
fn save_heif_enc(path: &Path, f: &Frame, s: &OutSettings, peak: Option<u32>) -> Result<()> {
    let tmp = path.with_extension("in.png");
    let b = if s.bits > 8 { 16 } else { 8 };
    write_png(&tmp, &f.ints(b)?, f.h, f.w, b, &[])?;
    let mut cmd = crate::command("heif-enc");
    cmd.args(["-q", &s.q.heic.to_string()]);
    if b == 16 {
        cmd.args(["-b", &s.bits.to_string()]); // 16비트 PNG 일 때만(8비트 PNG 에 -b 8 을 주면 거부)
    }
    cmd.args([
        "--matrix_coefficients",
        if s.primaries == "bt2020" { "9" } else { "1" },
        "--colour_primaries",
        &cicp_primaries(&s.primaries).to_string(),
        "--transfer_characteristic",
        &cicp_transfer(&s.transfer).to_string(),
        "--full_range_flag",
        "1",
    ]);
    if let (Some(p), "pq") = (peak, s.transfer.as_str()) {
        cmd.args(["--clli", &format!("{p},{p}")]);
    }
    let r = run(cmd.arg(&tmp).arg("-o").arg(path), "heif-enc");
    let _ = std::fs::remove_file(&tmp);
    r.map(|_| ())
}

/// 맥 HEIC: sips 로 TIFF → HEIC(sips 는 들어온 비트대로, 8 = 8비트 HEIC)
fn save_sips(path: &Path, f: &Frame, s: &OutSettings) -> Result<()> {
    let tmp = path.with_extension("in.tiff");
    let b = if s.bits > 8 { 16 } else { 8 };
    write_tiff(&tmp, &f.ints(b)?, f.h, f.w, b, &icc_bytes(&s.primaries, &s.transfer)?)?;
    let r = run(
        crate::command("sips")
            .args(["-s", "format", "heic", "-s", "formatOptions", &s.q.heic.to_string()])
            .arg(&tmp)
            .arg("--out")
            .arg(path),
        "sips",
    );
    let _ = std::fs::remove_file(&tmp);
    r.map(|_| ())
}

/// AVIF: ffmpeg(libaom)로 16비트 PNG → AVIF
fn save_avif(path: &Path, f: &Frame, s: &OutSettings) -> Result<()> {
    let tmp = path.with_extension("in.png");
    write_png(&tmp, &f.ints(16)?, f.h, f.w, 16, &[])?;
    let pix = if s.bits >= 10 { "yuv444p10le" } else { "yuv444p" };
    let (m, fp, ft) = (ff_matrix(&s.primaries), ff_primaries(&s.primaries), ff_transfer(&s.transfer));
    // 행렬을 직접 지정하지 않으면 ffmpeg가 옛 방식(BT.601)으로 바꿔 색이 틀어짐
    let vf =
        format!("scale=out_color_matrix={m}:out_range=pc,setparams=color_primaries={fp}:color_trc={ft}:colorspace={m}:range=pc");
    let r = run(
        crate::command("ffmpeg")
            .args(["-v", "error", "-y", "-i"])
            .arg(&tmp)
            .args([
                "-vf",
                &vf,
                "-c:v",
                "libaom-av1",
                "-still-picture",
                "1",
                "-crf",
                &s.q.avif_crf.to_string(),
                "-cpu-used",
                &s.q.avif_speed.to_string(),
                "-pix_fmt",
                pix,
                "-color_primaries",
                fp,
                "-color_trc",
                ft,
                "-colorspace",
                m,
                "-color_range",
                "pc",
                "-frames:v",
                "1",
            ])
            .arg(path),
        "ffmpeg",
    );
    let _ = std::fs::remove_file(&tmp);
    r.map(|_| ())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::photo::read::read_tiff;

    #[test]
    fn icc_built_in_for_every_target() {
        // 시스템 폴더를 안 읽음 → 윈도우에서도 SDR 저장이 됨
        for p in ["bt709", "p3", "bt2020"] {
            for t in ["sdr", "pq", "hlg"] {
                if p == "bt709" && t != "sdr" {
                    continue;
                }
                let b = icc_bytes(p, t).unwrap();
                assert_eq!(&b[36..40], b"acsp", "{p}/{t}");
            }
        }
    }

    #[test]
    fn photo_target_rules() {
        let info = MediaInfo {
            width: 4,
            height: 4,
            fps: 30.0,
            fps_str: "30".into(),
            frames: 1,
            bits: 16,
            primaries: "bt2020".into(),
            transfer: "pq".into(),
            matrix: "bt2020".into(),
            full_range: true,
            kind: "photo".into(),
            format: "jxl".into(),
            peak: None,
            untagged: Vec::new(),
        };
        let t = |f: &str, p: Option<&str>, v: Option<&str>, b: Option<u32>| Target {
            format: Some(f.into()),
            primaries: p.map(String::from),
            transfer: v.map(String::from),
            bits: b,
        };
        let defaults = engine::Settings::from_json(&serde_json::json!({})).unwrap();
        let get = |t: Target| {
            output_settings(&info, &t, Quality::from_settings(&defaults)).map(|(o, _)| (o.primaries, o.transfer, o.bits))
        };
        // 자동: 원본 따라(JPG 는 일반 밝기·P3)
        assert_eq!(get(Target::default()).unwrap(), ("bt2020".into(), "pq".into(), 16));
        assert_eq!(get(t("jpg", None, None, None)).unwrap(), ("p3".into(), "sdr".into(), 8));
        // 직접 고르기
        assert_eq!(get(t("tiff", Some("p3"), Some("sdr"), Some(8))).unwrap(), ("p3".into(), "sdr".into(), 8));
        assert_eq!(get(t("jpg", Some("bt2020"), None, None)).unwrap(), ("bt2020".into(), "sdr".into(), 8));
        // 안 되는 조합
        assert!(get(t("tiff", None, None, Some(10))).is_err()); // TIFF 10비트 없음
        assert!(get(t("png", None, None, Some(8))).is_err()); // HDR 원본 그대로 8비트
        assert!(get(t("jpg", None, Some("pq"), None)).is_err());
        assert!(get(t("avif", Some("xyz"), None, None)).is_err());
    }

    #[test]
    fn tiff_round_trip() {
        // 띠 여러 개(64줄 넘게)·짝 안 맞는 폭, 16·8비트: 다시 읽으면 같은 화소
        let (h, w) = (150, 37);
        let px: Vec<u16> = (0..h * w * 3).map(|i| ((i * 2654435761usize) >> 7) as u16).collect();
        let dir = std::env::temp_dir();
        for bits in [16u32, 8] {
            let p = dir.join(format!("vn_tiff_rt_{}_{bits}.tif", std::process::id()));
            let src: Vec<u16> = if bits == 16 { px.clone() } else { px.iter().map(|v| v & 0xff).collect() };
            write_tiff(&p, &src, h, w, bits, b"icc").unwrap();
            let (back, bh, bw, bb) = read_tiff(&p).unwrap();
            let _ = std::fs::remove_file(&p);
            assert_eq!((bh, bw, bb), (h, w, bits));
            let top = ((1u32 << bits) - 1) as f32;
            assert!(back.iter().zip(&src).all(|(a, &b)| *a == b as f32 / top));
        }
    }
}
