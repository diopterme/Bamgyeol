//! 노이즈 제거 엔진의 Rust 입구: C++ 코어(engine) + 영상 입출력(media)·사진 묶음(photo) + 완성본 만들기(render).
pub mod again;
pub mod disk;
pub mod engine;
pub mod lang;
pub mod media;
pub mod npy;
pub mod photo;
pub mod prof;
pub mod progress;
pub mod render;
pub mod source;
pub mod trails;

/// 바깥 도구(ffmpeg·cjxl·exiftool·vn-render …) 실행. 윈도우 창 앱에서 띄워도 까만 창이 안 뜨게
pub fn command(program: impl AsRef<std::ffi::OsStr>) -> std::process::Command {
    #[allow(unused_mut)] // 윈도우만 고침
    let mut c = std::process::Command::new(program);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        c.creation_flags(0x0800_0000); // CREATE_NO_WINDOW
    }
    c
}

/// 오류는 사용자에게 보일 문장 그대로(언어는 lang)(프로세스끼리도 글로 주고받음)
pub type Result<T> = std::result::Result<T, String>;

/// 입출력 오류에 무엇을 하다 났는지 붙임(원문 os error 번호는 남김 — disk::is_full_text 가 찾음)
pub(crate) fn io<T>(r: std::io::Result<T>, what: &str) -> Result<T> {
    r.map_err(|e| format!("{what}: {e}"))
}

/// 자식의 오류 출력을 끝까지 따로 읽음(안 읽으면 관이 차서 자식이 멈춤) → 끝나면 그 글
pub(crate) fn read_stderr(child: &mut std::process::Child) -> std::thread::JoinHandle<Vec<u8>> {
    use std::io::Read;
    let pipe = child.stderr.take();
    std::thread::spawn(move || {
        let mut b = Vec::new();
        if let Some(mut p) = pipe {
            let _ = p.read_to_end(&mut b);
        }
        b
    })
}

/// 도구 오류 글 줄이기: 길면 앞 n/2 + 뒤 n/2 — ffmpeg 는 진짜 까닭("height not divisible by 2")을 맨 앞에,
/// 끝엔 뒷정리 글만 써서 뒤만 남기면 까닭이 빠짐
pub(crate) fn tool_error_tail(bytes: &[u8], n: usize) -> String {
    let s = String::from_utf8_lossy(bytes);
    let chars: Vec<char> = s.trim().chars().collect();
    if chars.len() <= n {
        return chars.into_iter().collect();
    }
    let (head, back): (String, String) = (chars[..n / 2].iter().collect(), chars[chars.len() - n / 2..].iter().collect());
    format!("{head} … {back}")
}

/// 16비트 코드값을 바이트로(리틀 엔디언 — ffmpeg yuv444p10le·rgb48le 가 받는 순서, 맥(arm)·윈도우(x86) 다 리틀 엔디언)
pub(crate) fn as_le_bytes(v: &[u16]) -> &[u8] {
    #[cfg(target_endian = "big")]
    compile_error!("빅 엔디언은 지원 안 함");
    // u16 은 바이트 2개, 정렬은 u8 이 더 느슨함 → 같은 메모리를 바이트로 봐도 안전
    unsafe { std::slice::from_raw_parts(v.as_ptr() as *const u8, std::mem::size_of_val(v)) }
}
