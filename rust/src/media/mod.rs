//! 영상 입출력(ffmpeg·ffprobe 파이프): lab/media_in.py·media_out.py·render_video.py 의 영상 부분과 같은 명령.
use std::io::{Read, Write};
use std::path::Path;
use std::process::{Child, ChildStdin, Stdio};

use crate::engine::{CodeScale, Result};
use crate::lang::tr;
use crate::{read_stderr, tool_error_tail};

mod write;
pub use write::{concat, hw_h264, preview_writer, video_output, video_output_to, video_writer, VideoOut, VideoPick};
pub(crate) use write::{ff_matrix, ff_primaries, ff_transfer};

#[derive(Clone, Debug)]
pub struct MediaInfo {
    pub width: usize,
    pub height: usize,
    pub fps: f64,
    pub fps_str: String,
    pub frames: usize,
    pub bits: u32,
    pub primaries: String,
    pub transfer: String,
    pub matrix: String,
    pub full_range: bool,
    pub kind: String,          // video / photo / raw
    pub format: String,        // 사진 묶음: 원본 따라 저장할 형식(RAW 는 tiff)
    pub peak: Option<u32>,     // 사진 묶음 JXL PQ: 최대 밝기(nit)
    pub untagged: Vec<String>, // 원본에 표시가 없어 일반 값으로 본 것(primaries·transfer·matrix) — 화면 알림용
}

impl MediaInfo {
    pub fn to_json(&self) -> serde_json::Value {
        serde_json::json!({"width": self.width, "height": self.height, "fps": self.fps, "fps_str": self.fps_str,
                           "frames": self.frames, "bits": self.bits, "primaries": self.primaries, "transfer": self.transfer,
                           "matrix": self.matrix, "full_range": self.full_range, "kind": self.kind, "format": self.format,
                           "peak": self.peak, "untagged": self.untagged})
    }

    pub fn from_json(v: &serde_json::Value) -> Option<MediaInfo> {
        let n = |k: &str| v[k].as_u64();
        let t = |k: &str| v[k].as_str().map(String::from);
        Some(MediaInfo {
            width: n("width")? as usize,
            height: n("height")? as usize,
            fps: v["fps"].as_f64()?,
            fps_str: t("fps_str")?,
            frames: n("frames")? as usize,
            bits: n("bits")? as u32,
            primaries: t("primaries")?,
            transfer: t("transfer")?,
            matrix: t("matrix")?,
            full_range: v["full_range"].as_bool()?,
            kind: t("kind")?,
            format: t("format")?,
            peak: n("peak").map(|p| p as u32),
            untagged: v["untagged"].as_array()?.iter().filter_map(|x| x.as_str().map(String::from)).collect(),
        })
    }
}

/// 본 프로세스가 연 원본 정보를 자식(분석·조각) 프로세스에 넘기는 인자 값(--info): 자식이 영상을 끝까지 세거나
/// (ffprobe -count_packets) 사진 첫 장을 통째로 풀지 않게. 값 = {"path": 원본, "info": …}
pub fn info_arg(path: &str, info: &MediaInfo) -> String {
    serde_json::json!({"path": path, "info": info.to_json()}).to_string()
}

/// info_arg 로 받은 이 원본 정보(못 읽거나 다른 원본 것이면 None)
pub fn info_from_arg(path: &str, text: &str) -> Option<MediaInfo> {
    let v: serde_json::Value = serde_json::from_str(text).ok()?;
    (v["path"].as_str()? == path).then(|| MediaInfo::from_json(&v["info"])).flatten()
}

pub fn probe_video(path: &str) -> Result<MediaInfo> {
    if !Path::new(path).is_file() {
        return Err(crate::t!("영상 파일이 없습니다: {path}", "Video file not found: {path}"));
    }
    let out = crate::command("ffprobe")
        .args(["-v", "error", "-select_streams", "v:0", "-show_streams", "-count_packets", "-of", "json", path])
        .output()
        .map_err(|e| crate::t!("ffprobe 를 실행할 수 없습니다: {e}", "Could not run ffprobe: {e}"))?;
    if !out.status.success() {
        return Err(crate::t!("ffprobe 실패({}): {}", "ffprobe failed ({}): {}", out.status, tool_error_tail(&out.stderr, 400)));
    }
    let v: serde_json::Value = serde_json::from_slice(&out.stdout)
        .map_err(|e| crate::t!("ffprobe 결과를 못 읽음: {e}", "Could not read ffprobe output: {e}"))?;
    let s = v["streams"].get(0).ok_or(tr("영상 줄기가 없습니다", "No video stream"))?;
    let text = |k: &str| s[k].as_str().unwrap_or("").to_string();
    let rate = text("r_frame_rate");
    let (num, den) = rate.split_once('/').ok_or(tr("영상 속도를 못 읽음", "Could not read the video frame rate"))?;
    let (num, den): (f64, f64) = (
        num.parse().map_err(|_| tr("영상 속도", "video frame rate"))?,
        den.parse().map_err(|_| tr("영상 속도", "video frame rate"))?,
    );
    let (primaries, transfer, matrix, untagged) = color_tags(&text);
    let frames = frame_count(&text, num / den)?;
    Ok(MediaInfo {
        width: s["width"].as_u64().ok_or(tr("폭", "width"))? as usize,
        height: s["height"].as_u64().ok_or(tr("높이", "height"))? as usize,
        fps: num / den,
        fps_str: rate.clone(),
        frames,
        bits: pix_bits(&text("pix_fmt")),
        primaries: primaries.into(),
        transfer: transfer.into(),
        matrix: matrix.into(),
        full_range: text("color_range") == "pc",
        kind: "video".into(),
        format: "prores".into(),
        peak: None,
        untagged,
    })
}

/// ffprobe 색 꼬리표 → (색 범위, 밝기 방식, 행렬, 꼬리표가 없던 것)
fn color_tags(text: &dyn Fn(&str) -> String) -> (&'static str, &'static str, &'static str, Vec<String>) {
    let primaries = match text("color_primaries").as_str() {
        "bt2020" => "bt2020",
        "smpte432" => "p3",
        _ => "bt709",
    };
    let transfer = match text("color_transfer").as_str() {
        "smpte2084" => "pq",
        "arib-std-b67" => "hlg",
        _ => "sdr",
    };
    let matrix = if text("color_space") == "bt2020nc" { "bt2020" } else { "bt709" };
    let missing = |k: &str| matches!(text(k).as_str(), "" | "unknown" | "reserved" | "unspecified");
    let untagged = [("color_primaries", "primaries"), ("color_transfer", "transfer"), ("color_space", "matrix")]
        .into_iter()
        .filter(|(k, _)| missing(k))
        .map(|(_, n)| n.to_string())
        .collect();
    (primaries, transfer, matrix, untagged)
}

/// 풀리는 장 수. 잘라 낸 영상(편집 목록, 휴대폰에서 자르기 등)은 앞 GOP 패킷까지 세어져 실제로 풀리는 장보다 많음
/// → 끝 조각이 "원본이 예상보다 일찍 끝났습니다"로 실패. 길이 × 속도가 더 작으면 그쪽(보통 영상은 둘이 같음).
/// 속도는 r(rate)·avg 중 큰 쪽(가변 속도 영상에서 장 수를 줄여 잡지 않게)
fn frame_count(text: &dyn Fn(&str) -> String, rate: f64) -> Result<usize> {
    let packets: usize = text("nb_read_packets").parse().unwrap_or(0);
    let avg = text("avg_frame_rate")
        .split_once('/')
        .and_then(|(a, b)| Some(a.parse::<f64>().ok()? / b.parse::<f64>().ok()?))
        .filter(|v| v.is_finite())
        .unwrap_or(0.0);
    // 가변 속도(휴대폰 등): 장 번호를 시각으로 찾고(번호 ÷ 속도) 읽을 때 ffmpeg 가 고정 속도로 장을 복제·삭제 →
    // 조용히 다른 장이 섞임 → 막음.
    // ponytail: 막기만 함, 시각표(ffprobe 패킷 pts)로 찾게 하면 풀 수 있음
    if avg > 0.0 && (rate - avg).abs() / rate > VFR_TOLERANCE {
        return Err(crate::t!(
            "장 속도가 바뀌는 영상(가변 속도, 최대 {rate:.2}·평균 {avg:.2}장/초)은 아직 못 엽니다: 고정 속도로 바꿔 주세요 \
                            (예: ffmpeg -i 원본 -fps_mode cfr -r {avg:.0} -c:v prores_ks 새파일.mov)",
            "Videos with a changing frame rate (variable, max {rate:.2}, average {avg:.2} fps) cannot be opened yet: convert to a fixed rate \
                            (e.g. ffmpeg -i source -fps_mode cfr -r {avg:.0} -c:v prores_ks new.mov)"
        ));
    }
    let by_time = text("duration").parse::<f64>().ok().filter(|d| *d > 0.0).map(|d| (d * rate.max(avg) + 1e-3).floor() as usize);
    Ok(by_time.filter(|&n| n > 0 && n < packets).unwrap_or(packets))
}

/// media_in.probe_video: 끝이 p<숫자>le/be 면 처음 나오는 p<숫자>, 아니면 8
fn pix_bits(pix: &str) -> u32 {
    let ends = pix.ends_with("le") || pix.ends_with("be");
    let digits_before_end = ends && pix[..pix.len() - 2].ends_with(|c: char| c.is_ascii_digit());
    if !digits_before_end {
        return 8;
    }
    let b = pix.as_bytes();
    for i in 0..b.len() {
        if b[i] == b'p' && i + 1 < b.len() && b[i + 1].is_ascii_digit() {
            let n: String = pix[i + 1..].chars().take_while(|c| c.is_ascii_digit()).collect();
            return n.parse().unwrap_or(8);
        }
    }
    8
}

pub fn code_scale(bits: u32, full_range: bool) -> CodeScale {
    if full_range {
        let top = (1u64 << bits) as f64 - 1.0;
        return [0.0, top, 2f64.powi(bits as i32 - 1), top];
    }
    let k = 2f64.powi(bits as i32 - 8);
    [16.0 * k, 219.0 * k, 128.0 * k, 224.0 * k]
}

const BIG_READ_PIXELS: usize = 12_000_000; // 이보다 큰 장을 그대로 읽을 땐 장 안을 나눠 푸는 스레드(slice)만
const BIG_READ_THREADS: usize = 8; // 큰 장 한 장 풀기를 나누는 스레드(더 늘려도 빨라지지 않음, docs/performance.md)
                                   // ffmpeg 하나가 풀어 낼 장 크기 합(이만큼씩 나눠 따로 읽음 = ffmpeg 가 미리 쌓아 둘 수 있는 상한).
                                   // 작으면 ffmpeg 를 자주 새로 띄워 그 시간이 장당 시간에 붙음
const READ_AHEAD_BYTES: usize = 1 << 30;
const VFR_TOLERANCE: f64 = 0.05; // 최대·평균 장 속도가 이만큼 넘게 다르면 가변 속도로 보고 막음(29.97/30 같은 차는 통과)

/// [start, start+count) 장을 (3, H, W) 코드값(8비트도 u16 으로)으로 차례로 f 에 넘김.
/// size = (w, h) 면 칸 평균으로 줄여 읽음(분석용). media_in.read_video_codes 와 같은 묶음·명령.
pub fn read_codes(
    path: &str,
    info: &MediaInfo,
    start: usize,
    count: usize,
    size: Option<(usize, usize)>,
    f: impl FnMut(usize, Vec<u16>) -> Result<()>,
) -> Result<()> {
    read_codes_by(path, info, start, count, size, READ_AHEAD_BYTES, f)
}

/// read_codes 를 ffmpeg 하나에 ahead 바이트어치씩. 받는 쪽이 빠르거나 장을 다 들고 있을 거면(미리보기) 크게 —
/// ffmpeg 를 띄우는 시간이 적지 않음
pub fn read_codes_by(
    path: &str,
    info: &MediaInfo,
    start: usize,
    count: usize,
    size: Option<(usize, usize)>,
    ahead: usize,
    mut f: impl FnMut(usize, Vec<u16>) -> Result<()>,
) -> Result<()> {
    let (w, h) = size.unwrap_or((info.width, info.height));
    let per = (ahead / (w * h * 3 * if info.bits == 8 { 1 } else { 2 })).max(2);
    let (mut k, end) = (start, start + count);
    while k < end {
        let n = per.min(end - k);
        let got = read_batch(path, info, k, n, size, &mut f)?;
        k += got;
        if got < n {
            break;
        }
    }
    Ok(())
}

/// [start, start+count) 장을 날 코드값(yuv444p, 8비트 아니면 리틀 엔디언 16비트)으로 내보내는 ffmpeg. size = 줄여 읽기
fn read_cmd(path: &str, info: &MediaInfo, start: usize, count: usize, size: Option<(usize, usize)>) -> std::process::Command {
    let pix = if info.bits == 8 { "yuv444p".to_string() } else { format!("yuv444p{}le", info.bits) };
    let (w, h) = size.unwrap_or((info.width, info.height));
    // 반 장 앞에서 찾기(29.97 같은 속도에서 그 장을 지나치지 않게)
    let seek = format!("{:.6}", ((start as f64 - 0.5) / info.fps).max(0.0));
    let mut cmd = crate::command("ffmpeg");
    cmd.args(["-v", "error", "-ss", &seek]);
    if size.is_none() && w * h > BIG_READ_PIXELS {
        // 큰 장: 장 단위 스레드는 스레드마다 장을 미리 쌓아 둠 → 한 장 안을 나눠 푸는 스레드만(못 하는 형식은 1개)
        let n = std::thread::available_parallelism().map_or(1, |n| n.get()).min(BIG_READ_THREADS);
        cmd.args(["-threads", &n.to_string(), "-thread_type", "slice"]);
    }
    cmd.args(["-i", path]);
    if let Some((sw, sh)) = size {
        cmd.args(["-vf", &format!("scale={sw}:{sh}:flags=area")]);
    }
    cmd.args(["-frames:v", &count.to_string(), "-f", "rawvideo", "-pix_fmt", &pix, "-"]);
    cmd
}

fn read_batch(
    path: &str,
    info: &MediaInfo,
    start: usize,
    count: usize,
    size: Option<(usize, usize)>,
    f: &mut impl FnMut(usize, Vec<u16>) -> Result<()>,
) -> Result<usize> {
    let (w, h) = size.unwrap_or((info.width, info.height));
    let mut child = read_cmd(path, info, start, count, size)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| crate::t!("ffmpeg 를 실행할 수 없습니다: {e}", "Could not run ffmpeg: {e}"))?;
    let err_thread = read_stderr(&mut child);
    let wide = info.bits != 8;
    let n = w * h * 3;
    let mut buf = vec![0u8; n * if wide { 2 } else { 1 }];
    let mut out = child.stdout.take().ok_or(tr("ffmpeg 출력 연결 실패", "Could not connect ffmpeg output"))?;
    let mut got = 0;
    let mut res = Ok(());
    while got < count {
        if out.read_exact(&mut buf).is_err() {
            break;
        }
        let codes: Vec<u16> = if wide {
            buf.chunks_exact(2).map(|c| u16::from_le_bytes([c[0], c[1]])).collect()
        } else {
            buf.iter().map(|&c| c as u16).collect()
        };
        if let Err(e) = f(start + got, codes) {
            res = Err(e);
            break;
        }
        got += 1;
    }
    drop(out);
    if res.is_err() {
        // 받는 쪽이 그만둠
        let _ = child.kill();
    }
    let st = child.wait().map_err(|e| e.to_string())?;
    let err = err_thread.join().unwrap_or_default();
    res?;
    if !st.success() {
        return Err(crate::t!("ffmpeg 읽기 실패: {}", "ffmpeg read failed: {}", tool_error_tail(&err, 400)));
    }
    Ok(got)
}

/// ffmpeg 에 날 바이트를 흘려 넣는 저장기(닫을 때 실패 확인).
pub struct Pipe {
    child: Child,
    stdin: Option<ChildStdin>,
    err: Option<std::thread::JoinHandle<Vec<u8>>>,
    what: &'static str,
}

impl Pipe {
    fn spawn(args: &[String], what: &'static str) -> Result<Self> {
        let mut child = crate::command("ffmpeg")
            .args(args)
            .stdin(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()
            .map_err(|e| crate::t!("ffmpeg 를 실행할 수 없습니다: {e}", "Could not run ffmpeg: {e}"))?;
        let err = read_stderr(&mut child);
        let stdin = child.stdin.take();
        Ok(Pipe { child, stdin, err: Some(err), what })
    }

    pub fn write(&mut self, bytes: &[u8]) -> Result<()> {
        let Some(stdin) = self.stdin.as_mut() else {
            return Err(crate::t!("{} 쓰기 실패: 앞서 끊김", "{} write failed: connection closed earlier", self.what));
        };
        let Err(e) = stdin.write_all(bytes) else { return Ok(()) };
        // ffmpeg 가 먼저 죽어 관이 끊김 → 그 까닭(디스크 가득 등)을 붙임(disk::is_full_text 가 알아보게)
        drop(self.stdin.take());
        let _ = self.child.wait();
        let err = self.err.take().and_then(|h| h.join().ok()).unwrap_or_default();
        Err(crate::t!(
            "{} 쓰기 실패: {e} — ffmpeg: {}",
            "{} write failed: {e}. ffmpeg: {}",
            self.what,
            tool_error_tail(&err, 400)
        ))
    }

    pub fn close(mut self) -> Result<()> {
        drop(self.stdin.take());
        let st = self.child.wait().map_err(|e| e.to_string())?;
        let err = self.err.take().and_then(|h| h.join().ok()).unwrap_or_default();
        if !st.success() {
            return Err(crate::t!("ffmpeg {} 실패: {}", "ffmpeg {} failed: {}", self.what, tool_error_tail(&err, 400)));
        }
        Ok(())
    }
}

/// 오류로 일찍 끝나도 ffmpeg 를 거둠(입력을 닫으면 스스로 끝남 — 끄지 않음)
impl Drop for Pipe {
    fn drop(&mut self) {
        drop(self.stdin.take());
        let _ = self.child.wait();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bits_from_pix_fmt() {
        assert_eq!(pix_bits("yuv422p10le"), 10);
        assert_eq!(pix_bits("yuv420p"), 8);
        assert_eq!(pix_bits("yuv444p12le"), 12);
        assert_eq!(pix_bits("p010le"), 10);
        assert_eq!(code_scale(10, false), [64.0, 876.0, 512.0, 896.0]);
    }

    /// 색 표시 없는 영상(E10): 표시가 없으면 untagged 에 이름이 남고 값은 일반(bt709·sdr)으로
    #[test]
    fn untagged_color() {
        let dir = std::env::temp_dir().join(format!("vn_untagged_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let (a, b) = (dir.join("none.mp4"), dir.join("tagged.mp4"));
        let ff = |extra: &[&str], out: &std::path::Path| {
            let st = std::process::Command::new("ffmpeg")
                .args([
                    "-v",
                    "error",
                    "-y",
                    "-f",
                    "lavfi",
                    "-i",
                    "testsrc=size=160x90:rate=30",
                    "-frames:v",
                    "3",
                    "-c:v",
                    "libx264",
                    "-pix_fmt",
                    "yuv420p",
                ])
                .args(extra)
                .arg(out)
                .status();
            st.map(|s| s.success()).unwrap_or(false)
        };
        if !ff(&[], &a)
            || !ff(&["-bsf:v", "h264_metadata=colour_primaries=1:transfer_characteristics=1:matrix_coefficients=1"], &b)
        {
            eprintln!("ffmpeg 없음 → 건너뜀");
            return;
        }
        let none = probe_video(a.to_str().unwrap()).unwrap();
        let tagged = probe_video(b.to_str().unwrap()).unwrap();
        let _ = std::fs::remove_dir_all(&dir);
        assert_eq!(none.untagged, ["primaries", "transfer", "matrix"]);
        assert_eq!((none.primaries.as_str(), none.transfer.as_str()), ("bt709", "sdr"));
        assert!(tagged.untagged.is_empty(), "{:?}", tagged.untagged);
    }
}
