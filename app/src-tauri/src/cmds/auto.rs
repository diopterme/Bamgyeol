//! 자동 시험(VN_APP_AUTO=원본 경로): 화면이 스스로 열고 미리보기·작업 줄을 돌려 보고 VN_APP_AUTO_LOG 에 적음
use serde_json::{json, Value};

/// 자동 시험(VN_APP_AUTO=원본 경로): 화면이 스스로 열고 미리보기·작업 줄을 돌려 보고 VN_APP_AUTO_LOG 에 적음
pub fn auto_target() -> Option<Value> {
    let src = std::env::var("VN_APP_AUTO").ok()?;
    Some(json!({"src": src, "out": std::env::var("VN_APP_AUTO_OUT").ok()}))
}

/// 자동 시험이 아닐 때(VN_APP_AUTO 없음)는 아무것도 안 함 — 서버 모드에선 같은 망 누구나 "END" 로 서버를 끌 수 있음
pub fn auto_log(line: String) {
    if std::env::var_os("VN_APP_AUTO").is_none() {
        return;
    }
    eprintln!("[자동 시험] {line}");
    if let Ok(p) = std::env::var("VN_APP_AUTO_LOG") {
        use std::io::Write;
        if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(p) {
            let _ = writeln!(f, "{line}");
        }
    }
    if line == "END" {
        std::process::exit(0);
    }
}
