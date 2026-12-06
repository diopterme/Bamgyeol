// 원격 HDR 미리보기: 브라우저가 http 주소에선 WebGPU 를 안 줌 → 서버가 HDR AVIF(BT.2020 PQ)로 만들어 보내고
// 화면은 <img> 로 그대로 띄움(브라우저는 http 에서도 HDR 사진을 HDR 밝기로 보여 줌).
use std::io::Write;
use std::process::Stdio;
use std::sync::atomic::{AtomicUsize, Ordering};

const WHITE_NITS: f32 = 203.0; // 선형 1 = 보통 흰색(BT.2408), cpp/src/preview.cpp 와 같음

fn pq(nits: f32) -> f32 {
    let (m1, m2, c1, c2, c3) = (0.159_301_76, 78.843_75, 0.835_937_5, 18.851_562, 18.6875);
    let y = (nits / 10_000.0).clamp(0.0, 1.0).powf(m1);
    ((c1 + c2 * y) / (1.0 + c3 * y)).powf(m2)
}

/// 선형 BT.2020 RGB(1 = 보통 흰색) h×w → HDR AVIF 바이트. 홀수 크기는 오른쪽·아래 한 줄 늘림(4:2:0)
pub fn encode(lin: &[f32], h: usize, w: usize) -> Result<Vec<u8>, String> {
    let mut raw = Vec::with_capacity(lin.len() * 2);
    for &v in lin {
        raw.extend(((pq(v * WHITE_NITS) * 65535.0).round() as u16).to_le_bytes());
    }
    // AVIF 는 앞으로 돌아가 쓰므로 파이프 대신 임시 파일
    static SEQ: AtomicUsize = AtomicUsize::new(0);
    let out =
        std::env::temp_dir().join(format!("bamgyeol_pv_{}_{}.avif", std::process::id(), SEQ.fetch_add(1, Ordering::Relaxed)));
    let res = run_ffmpeg(&raw, h, w, &out).and_then(|_| {
        std::fs::read(&out).map_err(|e| vn::t!("HDR 미리보기 읽기 실패: {e}", "Couldn't read the HDR preview: {e}"))
    });
    let _ = std::fs::remove_file(&out);
    res
}

fn run_ffmpeg(raw: &[u8], h: usize, w: usize, out: &std::path::Path) -> Result<(), String> {
    let mut c = vn::command("ffmpeg")
        .args([
            "-v",
            "error",
            "-y",
            "-f",
            "rawvideo",
            "-pix_fmt",
            "rgb48le",
            "-s",
            &format!("{w}x{h}"),
            "-i",
            "pipe:0",
            "-vf",
            "pad=ceil(iw/2)*2:ceil(ih/2)*2,scale=out_color_matrix=bt2020:out_range=full,format=yuv420p10le,\
                setparams=color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc:range=pc",
            "-c:v",
            "libsvtav1",
            "-preset",
            "12",
            "-crf",
            "20",
            "-frames:v",
            "1",
            "-f",
            "avif",
        ])
        .arg(out)
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| vn::t!("HDR 미리보기 만들기(ffmpeg) 실행 실패: {e}", "Couldn't run ffmpeg for the HDR preview: {e}"))?;
    let wrote = c.stdin.take().unwrap().write_all(raw);
    let o = c.wait_with_output().map_err(|e| e.to_string())?;
    if !o.status.success() || wrote.is_err() {
        let msg = String::from_utf8_lossy(&o.stderr);
        let msg = msg.lines().filter(|l| !l.starts_with("Svt")).collect::<Vec<_>>().join(" ");
        return Err(vn::t!("HDR 미리보기 만들기 실패: {msg}", "Couldn't make the HDR preview: {msg}"));
    }
    Ok(())
}
