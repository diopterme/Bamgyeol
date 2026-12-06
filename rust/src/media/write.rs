//! 영상 저장: 형식·색·비트 고르기와 ffmpeg 저장기(lab/media_out.py 의 영상 부분)
use std::process::Stdio;
use std::sync::OnceLock;

use super::{MediaInfo, Pipe};
use crate::engine::Result;
use crate::lang::tr;
use crate::tool_error_tail;

/// 우리 색 이름 → ffmpeg 꼬리표
pub(crate) fn ff_primaries(p: &str) -> &'static str {
    match p {
        "bt2020" => "bt2020",
        "p3" => "smpte432",
        _ => "bt709",
    }
}
pub(crate) fn ff_transfer(t: &str) -> &'static str {
    match t {
        "pq" => "smpte2084",
        "hlg" => "arib-std-b67",
        _ => "bt709",
    }
}

/// 영상 저장 설정(media_out.decide_output 의 영상 부분): 원본 따라 + 사용자 형식·비트
pub struct VideoOut {
    pub target: String, // prores / hevc / h264
    pub bits: u32,
    pub primaries: String,
    pub transfer: String,
    pub convert: bool,   // 원본과 밝기 방식·색 범위가 달라 RGB 로 바꿔 넘김(H.264 + HDR 등)
    pub profile: String, // prores proxy·lt·422·hq·4444 / hevc main·main10·main422-10·main444-10 / h264 high
    pub crf: u32,        // HEVC·H.264 화질(낮을수록 좋고 큼)
}

/// 영상 저장 고르기(없으면 원본 따라·기본값). 작업 기록(settings.json)의 같은 이름 칸에서도 읽음
#[derive(Default, Clone, Copy)]
pub struct VideoPick<'a> {
    pub target: Option<&'a str>,
    pub bits: Option<u32>,
    pub color: Option<&'a str>,
    pub tone: Option<&'a str>,
    pub profile: Option<&'a str>,
    pub crf: Option<u32>,
}

impl<'a> VideoPick<'a> {
    pub fn from_cfg(cfg: &'a serde_json::Value) -> Self {
        let n = |k: &str| cfg[k].as_u64().map(|v| v as u32);
        VideoPick {
            target: cfg["video"].as_str(),
            bits: n("video_bits"),
            color: cfg["video_color"].as_str(),
            tone: cfg["video_tone"].as_str(),
            profile: cfg["video_profile"].as_str(),
            crf: n("video_crf"),
        }
    }
}

const PRORES_PROFILES: [&str; 5] = ["proxy", "lt", "422", "hq", "4444"];
const HEVC_PROFILES: [&str; 4] = ["main", "main10", "main422-10", "main444-10"];
const DEFAULT_CRF: u32 = 14;
const MAX_CRF: u32 = 51;

const MAX_8K: (usize, usize) = (8192, 4320);

impl VideoOut {
    pub fn ext(&self) -> &'static str {
        if self.target == "prores" {
            ".mov"
        } else {
            ".mp4"
        }
    }
}

pub fn video_output(info: &MediaInfo, target: Option<&str>, bits: Option<u32>) -> Result<(VideoOut, Vec<String>)> {
    video_output_to(info, &VideoPick { target, bits, ..Default::default() })
}

/// color·tone = 저장 색 범위·밝기 방식 직접 고르기(없으면 원본 따라). H.264 는 그래도 일반 색·일반 밝기.
/// profile = 형식마다 프로파일(HEVC 는 비트·크로마가 따라옴), crf = HEVC·H.264 화질
pub fn video_output_to(info: &MediaInfo, pick: &VideoPick) -> Result<(VideoOut, Vec<String>)> {
    let target = pick.target.unwrap_or("prores").to_string();
    let default_bits = match target.as_str() {
        "prores" | "hevc" => 10,
        "h264" => 8,
        other => return Err(crate::t!("지원 안 하는 영상 형식: {other}", "Unsupported video format: {other}")),
    };
    check_pick(info, &target, pick)?;
    let mut notes = Vec::new();
    let (mut primaries, mut transfer) =
        (pick.color.unwrap_or(&info.primaries).to_string(), pick.tone.unwrap_or(&info.transfer).to_string());
    if target == "h264" && transfer != "sdr" {
        notes.push(
            tr(
                "HDR이 사라집니다: 이 형식은 일반 밝기만 담아서 일반 밝기로 바꿔 저장합니다.",
                "HDR will be lost: this format only holds SDR, so it is saved as SDR.",
            )
            .to_string(),
        );
        transfer = "sdr".into();
    }
    if target == "h264" && primaries != "bt709" {
        notes.push(
            tr("H.264는 공유용이라 일반 색으로 저장합니다.", "H.264 is for sharing, so it is saved in standard color.")
                .to_string(),
        );
        primaries = "bt709".into();
    }
    let b = video_bits(&target, pick, default_bits, &transfer, &mut notes)?;
    let convert = (primaries.as_str(), transfer.as_str()) != (info.primaries.as_str(), info.transfer.as_str());
    let profile = match (target.as_str(), pick.profile) {
        ("prores", p) => p.unwrap_or("hq"),
        ("hevc", Some("main") | None) if b == 10 => "main10", // HDR 이라 10비트로 올렸으면 프로파일도
        ("hevc", Some(p)) => p,
        ("hevc", None) => "main",
        _ => "high",
    }
    .to_string();
    let vo = VideoOut { target, bits: b, primaries, transfer, convert, profile, crf: pick.crf.unwrap_or(DEFAULT_CRF) };
    let (cw, ch) = coded_size(&vo, info.width, info.height);
    if (cw, ch) != (info.width, info.height) {
        notes.push(crate::t!(
            "가로·세로가 홀수라 이 형식으로는 {cw}×{ch} 로 끝 한 줄을 잘라 저장합니다.",
            "Width or height is odd, so this format saves at {cw}×{ch}, cropping the last line."
        ));
    }
    Ok((vo, notes))
}

/// 고른 색·밝기·크기·프로파일·화질이 이 형식에서 되는지
fn check_pick(info: &MediaInfo, target: &str, pick: &VideoPick) -> Result<()> {
    if let Some(c) = pick.color.filter(|c| !["bt709", "p3", "bt2020"].contains(c)) {
        return Err(crate::t!(
            "영상 색 범위는 bt709·p3·bt2020 중 하나입니다: {c}",
            "Video color must be bt709, p3 or bt2020: {c}"
        ));
    }
    if let Some(t) = pick.tone.filter(|t| !["sdr", "pq", "hlg"].contains(t)) {
        return Err(crate::t!("영상 밝기 방식은 sdr·pq·hlg 중 하나입니다: {t}", "Video brightness must be sdr, pq or hlg: {t}"));
    }
    if target != "prores" && (info.width > MAX_8K.0 || info.height > MAX_8K.1) {
        return Err(tr(
            "이 형식은 8K(8192×4320)까지만 됩니다: ProRes나 사진(낱장) 저장을 쓰세요.",
            "This format supports up to 8K (8192×4320): use ProRes or save as photos.",
        )
        .into());
    }
    let allowed: &[&str] = match target {
        "prores" => &PRORES_PROFILES,
        "hevc" => &HEVC_PROFILES,
        _ => &["high"],
    };
    if let Some(p) = pick.profile.filter(|p| !allowed.contains(p)) {
        return Err(crate::t!(
            "{target} 프로파일은 {} 중 하나입니다: {p}",
            "{target} profile must be one of {}: {p}",
            allowed.join("·")
        ));
    }
    if target == "prores" && pick.crf.is_some() {
        return Err(tr(
            "ProRes 는 화질 숫자 대신 프로파일(proxy·lt·422·hq·4444)로 고릅니다",
            "ProRes uses a profile (proxy, lt, 422, hq, 4444) instead of a quality number",
        )
        .into());
    }
    if let Some(c) = pick.crf.filter(|&c| c > MAX_CRF) {
        return Err(crate::t!("영상 화질 숫자는 0~{MAX_CRF} 입니다: {c}", "Video quality must be 0 to {MAX_CRF}: {c}"));
    }
    Ok(())
}

/// 저장 비트: HEVC 는 프로파일이 정함(main = 8비트), ProRes 는 늘 10, H.264 는 8, HDR 은 10 이상
fn video_bits(target: &str, pick: &VideoPick, default_bits: u32, transfer: &str, notes: &mut Vec<String>) -> Result<u32> {
    let bits = match (target, pick.profile, pick.bits) {
        ("hevc", Some(p), Some(b)) if b != if p == "main" { 8 } else { 10 } => {
            return Err(crate::t!("HEVC 프로파일 {p} 와 비트 {b} 가 맞지 않습니다", "HEVC profile {p} does not match {b} bit"))
        }
        ("hevc", Some(p), _) => Some(if p == "main" { 8 } else { 10 }),
        _ => pick.bits,
    };
    let mut b = match (target, bits) {
        ("prores", _) => 10,
        (_, Some(v)) if v == 8 || v == 10 => v,
        (_, Some(v)) => return Err(crate::t!("영상 비트는 8 또는 10 입니다: {v}", "Video bit depth must be 8 or 10: {v}")),
        _ => default_bits,
    };
    if target == "h264" && b != 8 {
        notes.push(
            tr(
                "H.264는 8비트로 저장합니다(10비트 H.264는 재생되는 곳이 드뭅니다).",
                "H.264 is saved in 8 bit (10-bit H.264 plays in few places).",
            )
            .to_string(),
        );
        b = 8;
    }
    if transfer != "sdr" && b < 10 {
        notes.push(
            tr("HDR은 10비트 이상이 필요해서 10비트로 올렸습니다.", "HDR needs 10 bit or more, so it was raised to 10 bit.")
                .to_string(),
        );
        b = 10;
    }
    Ok(b)
}

/// 저장 크기: 4:2:0 은 가로·세로, 4:2:2 는 가로가 짝수여야 인코더가 열림 → 홀수면 끝 한 줄을 잘라 냄
fn coded_size(vo: &VideoOut, w: usize, h: usize) -> (usize, usize) {
    let chroma = match (vo.target.as_str(), vo.profile.as_str()) {
        ("prores", "4444") | ("hevc", "main444-10") => "444",
        ("prores", _) | ("hevc", "main422-10") => "422",
        _ => "420",
    };
    match chroma {
        "420" => (w / 2 * 2, h / 2 * 2),
        "422" => (w / 2 * 2, h),
        _ => (w, h),
    }
}

/// ffmpeg 행렬 꼬리표(우리 matrix 이름과 달리 bt2020 은 bt2020nc)
pub(crate) fn ff_matrix(primaries: &str) -> &'static str {
    if primaries == "bt2020" {
        "bt2020nc"
    } else {
        "bt709"
    }
}

/// 영상 저장(media_out.VideoWriter). 받는 것: 바꿀 것 없으면 (3, H, W) 10비트 코드값(yuv444p10le),
/// vo.convert 면 (H, W, 3) 16비트 R'G'B'(rgb48le, 저장 쪽 밝기 방식·색으로 이미 바꾼 것)
pub fn video_writer(path: &str, info: &MediaInfo, vo: &VideoOut) -> Result<Pipe> {
    let m = ff_matrix(&vo.primaries);
    let (p, t) = (ff_primaries(&vo.primaries), ff_transfer(&vo.transfer));
    let tags = format!("setparams=color_primaries={p}:color_trc={t}:colorspace={m}:range=tv");
    let (in_pix, mut vf) = if vo.convert {
        ("rgb48le", format!("scale=out_color_matrix={}:out_range=tv,{tags}", if m == "bt2020nc" { "bt2020" } else { "bt709" }))
    } else {
        ("yuv444p10le", tags)
    };
    let (cw, ch) = coded_size(vo, info.width, info.height);
    if (cw, ch) != (info.width, info.height) {
        vf = format!("crop={cw}:{ch}:0:0,{vf}");
    }
    let size = format!("{}x{}", info.width, info.height);
    let mut args = strings(&["-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", in_pix, "-s", &size, "-r", &info.fps_str]);
    args.extend(strings(&["-i", "-", "-vf", &vf]));
    args.extend(codec_args(vo, (p, t, m)));
    args.extend(strings(&["-color_primaries", p, "-color_trc", t, "-colorspace", m, "-color_range", "tv", path]));
    Pipe::spawn(&args, tr("저장", "output"))
}

fn strings(v: &[&str]) -> Vec<String> {
    v.iter().map(|s| s.to_string()).collect()
}

/// 형식마다 인코더 인자. tags = ffmpeg 꼬리표(색 범위, 밝기 방식, 행렬)
fn codec_args(vo: &VideoOut, tags: (&str, &str, &str)) -> Vec<String> {
    let pix = |sub: &str| format!("yuv{sub}p{}", if vo.bits == 8 { "" } else { "10le" });
    let crf = vo.crf.to_string();
    match vo.target.as_str() {
        "prores" => {
            let n = PRORES_PROFILES.iter().position(|p| *p == vo.profile).unwrap_or(3).to_string();
            let px = if vo.profile == "4444" { "yuv444p10le" } else { "yuv422p10le" };
            strings(&["-c:v", "prores_ks", "-profile:v", &n, "-vendor", "apl0", "-pix_fmt", px])
        }
        "h264" => strings(&["-c:v", "libx264", "-crf", &crf, "-preset", "medium", "-pix_fmt", &pix("420")]),
        _ => {
            let sub = match vo.profile.as_str() {
                "main422-10" => "422",
                "main444-10" => "444",
                _ => "420",
            };
            let params = x265_params(vo, tags);
            strings(&["-c:v", "libx265", "-crf", &crf, "-preset", "medium", "-tag:v", "hvc1", "-pix_fmt", &pix(sub)])
                .into_iter()
                .chain(strings(&["-x265-params", &params]))
                .collect()
        }
    }
}

fn x265_params(vo: &VideoOut, (p, t, m): (&str, &str, &str)) -> String {
    let mut params = vec![
        format!("colorprim={p}"),
        format!("transfer={t}"),
        format!("colormatrix={m}"),
        "repeat-headers=1".into(),
        "log-level=error".into(),
    ];
    if vo.transfer == "pq" {
        // HDR10 표시(가장 밝은 점 MaxCLL 은 조각마다 따로 돌아 모름 → 마스터링 화면 정보만)
        params.push("hdr10=1".into());
        params.push(format!("master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L({},1)", 1000 * 10000));
    }
    params.join(":")
}

/// 하드웨어 H.264 인코더(맥 videotoolbox, NVIDIA nvenc), 없으면 None
pub fn hw_h264() -> Option<&'static str> {
    static FOUND: OnceLock<Option<&'static str>> = OnceLock::new();
    *FOUND.get_or_init(|| {
        let out = crate::command("ffmpeg").args(["-hide_banner", "-encoders"]).output().ok()?;
        let list = String::from_utf8_lossy(&out.stdout);
        let found = ["h264_videotoolbox", "h264_nvenc"].into_iter().find(|e| list.contains(&format!(" {e} ")))?;
        if found == "h264_nvenc" {
            // 목록에 있어도 NVIDIA GPU 가 없으면 못 씀 → 한 장 시험
            let ok = crate::command("ffmpeg")
                .args(["-v", "error", "-f", "lavfi", "-i", "color=s=256x256:d=0.1", "-c:v", "h264_nvenc", "-f", "null", "-"])
                .stdout(Stdio::null())
                .stderr(Stdio::null())
                .status()
                .map(|s| s.success())
                .unwrap_or(false);
            if !ok {
                return None;
            }
        }
        Some(found)
    })
}

/// 비교용 SDR 미리보기 H.264(받는 것: (h, w, 3) 8비트)
pub fn preview_writer(path: &str, size: (usize, usize), fps: &str) -> Result<Pipe> {
    // 하드웨어 30Mbps(2K 미리보기) ≈ libx264 crf 17 화질
    let codec: Vec<&str> = match hw_h264() {
        Some(hw) => vec!["-c:v", hw, "-b:v", "30M"],
        None => vec!["-c:v", "libx264", "-crf", "17", "-preset", "medium"],
    };
    let size = format!("{}x{}", size.0, size.1);
    let mut args = strings(&["-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", &size, "-r", fps, "-i", "-"]);
    args.extend(strings(&["-vf", "crop=trunc(iw/2)*2:trunc(ih/2)*2"]));
    args.extend(strings(&codec));
    args.extend(strings(&["-pix_fmt", "yuv420p", "-movflags", "+faststart", path]));
    Pipe::spawn(&args, tr("미리보기 저장", "preview output"))
}

/// 조각 파일들을 다시 인코딩 없이 이어 붙임(jobs.concat)
pub fn concat(chunks: &[String], out_path: &str) -> Result<()> {
    let listing = format!("{out_path}.txt");
    let mut text = String::new();
    for c in chunks {
        let abs =
            std::fs::canonicalize(c).map_err(|e| crate::t!("조각 파일이 없습니다 {c}: {e}", "Chunk file not found {c}: {e}"))?;
        // 작은따옴표 안에선 ' 를 '\'' 로(닫고, 탈출한 ', 다시 엶) — 경로에 ' 가 있어도 이어 붙이기가 되게
        text += &format!("file '{}'\n", abs.display().to_string().replace('\'', "'\\''"));
    }
    std::fs::write(&listing, text).map_err(|e| e.to_string())?;
    let res = crate::command("ffmpeg")
        .args(["-v", "error", "-y", "-f", "concat", "-safe", "0", "-i", &listing, "-c", "copy", out_path])
        .output();
    let _ = std::fs::remove_file(&listing);
    let res = res.map_err(|e| crate::t!("ffmpeg 를 실행할 수 없습니다: {e}", "Could not run ffmpeg: {e}"))?;
    if !res.status.success() {
        return Err(crate::t!("이어 붙이기 실패: {}", "Joining failed: {}", tool_error_tail(&res.stderr, 300)));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::media::MediaInfo;

    fn hdr_info(width: usize, height: usize) -> MediaInfo {
        MediaInfo {
            width,
            height,
            fps: 30.0,
            fps_str: "30".into(),
            frames: 1,
            bits: 10,
            primaries: "bt2020".into(),
            transfer: "pq".into(),
            matrix: "bt2020".into(),
            full_range: false,
            kind: "video".into(),
            format: "prores".into(),
            peak: None,
            untagged: Vec::new(),
        }
    }

    #[test]
    fn video_output_rules() {
        let pick = |target: &'static str| VideoPick { target: Some(target), ..Default::default() };
        let info = hdr_info(3840, 2160);
        // 기본 = ProRes hq 10비트, 원본 색 그대로
        let (vo, notes) = video_output_to(&info, &VideoPick::default()).unwrap();
        assert_eq!((vo.target.as_str(), vo.profile.as_str(), vo.bits, vo.convert), ("prores", "hq", 10, false));
        assert!(notes.is_empty());
        // H.264 = 일반 색·일반 밝기·8비트로 바꾸고 알림
        let (vo, notes) = video_output_to(&info, &pick("h264")).unwrap();
        assert_eq!((vo.primaries.as_str(), vo.transfer.as_str(), vo.bits, vo.convert), ("bt709", "sdr", 8, true));
        assert_eq!(notes.len(), 2);
        // HEVC + HDR = main10 으로 올림
        let (vo, _) = video_output_to(&info, &pick("hevc")).unwrap();
        assert_eq!((vo.profile.as_str(), vo.bits), ("main10", 10));
        // 안 되는 고르기
        assert!(video_output_to(&info, &VideoPick { crf: Some(10), ..pick("prores") }).is_err());
        assert!(video_output_to(&info, &VideoPick { profile: Some("main"), bits: Some(10), ..pick("hevc") }).is_err());
        assert!(video_output_to(&info, &VideoPick { crf: Some(MAX_CRF + 1), ..pick("hevc") }).is_err());
        assert!(video_output_to(&info, &VideoPick { color: Some("srgb"), ..pick("hevc") }).is_err());
        assert!(video_output_to(&hdr_info(9000, 5000), &pick("hevc")).is_err());
        // 홀수 크기: 4:2:0 은 끝 한 줄을 잘라 저장한다고 알림
        let (_, notes) = video_output_to(&hdr_info(3841, 2161), &pick("hevc")).unwrap();
        assert!(notes.iter().any(|n| n.contains("3840×2160")));
    }
}
