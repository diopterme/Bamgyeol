//! 저장할 드라이브 남은 공간 — 다 차면 사진이 반쯤 쓰이다 엉뚱한 오류로 멈추므로 미리 재서 알림
use std::path::{Component, Path};

pub const GB: f64 = (1u64 << 30) as f64;

/// dir 이 있는 드라이브의 남은 공간(GB). 못 재면 None(검사 건너뜀)
#[cfg(windows)]
pub fn free_gb(dir: &str) -> Option<f64> {
    use std::os::windows::ffi::OsStrExt;
    #[link(name = "kernel32")]
    extern "system" {
        fn GetDiskFreeSpaceExW(dir: *const u16, free: *mut u64, total: *mut u64, total_free: *mut u64) -> i32;
    }
    let wide: Vec<u16> = std::ffi::OsStr::new(dir).encode_wide().chain([0]).collect();
    let mut free = 0u64;
    let ok = unsafe { GetDiskFreeSpaceExW(wide.as_ptr(), &mut free, std::ptr::null_mut(), std::ptr::null_mut()) };
    (ok != 0).then(|| free as f64 / GB)
}

#[cfg(not(windows))]
pub fn free_gb(dir: &str) -> Option<f64> {
    let o = crate::command("df").args(["-Pk", dir]).output().ok()?;
    let text = String::from_utf8_lossy(&o.stdout);
    // 장치 이름·붙은 자리에 빈칸이 있을 수 있어 "쓴 %" 바로 앞 칸 = 남은 KB
    let f: Vec<&str> = text.lines().nth(1)?.split_whitespace().collect();
    let i = f.iter().position(|x| x.ends_with('%'))?;
    Some(f.get(i.checked_sub(1)?)?.parse::<f64>().ok()? * 1024.0 / GB)
}

/// 오류 글에 드라이브가 꽉 찼다는 말이 있나(윈도우 112·39, 맥·리눅스 28)
pub fn is_full_text(t: &str) -> bool {
    ["os error 112", "os error 39", "os error 28", "No space left", "디스크 공간이 부족"].iter().any(|m| t.contains(m))
}

/// 화면에 보일 말
pub fn full_msg(dir: &str, need: Option<f64>) -> String {
    let drive = match Path::new(dir).components().next() {
        Some(Component::Prefix(p)) => format!("{} ", p.as_os_str().to_string_lossy()),
        _ => String::new(),
    };
    let left = free_gb(dir).map(|f| crate::t!("남은 {f:.1}GB", "{f:.1}GB free"));
    let need = need.map(|n| crate::t!("적어도 {n:.1}GB 필요", "needs at least {n:.1}GB"));
    let why = [left, need].into_iter().flatten().collect::<Vec<_>>().join(", ");
    let why = if why.is_empty() { why } else { crate::t!("({why})", " ({why})") };
    crate::t!(
        "저장할 {drive}드라이브 공간이 모자라 멈췄습니다{why}. 공간을 비운 뒤 이어가기를 누르세요",
        "Stopped because the destination {drive}drive is out of space{why}. Free up space, then press resume."
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn measures_and_detects() {
        assert!(free_gb(".").is_some_and(|f| f > 0.0));
        assert!(is_full_text("JPG: 디스크 공간이 부족합니다. (os error 112)"));
        assert!(is_full_text("No space left on device (os error 28)"));
        assert!(!is_full_text("Truncated JPEG 2000 box"));
    }
}
