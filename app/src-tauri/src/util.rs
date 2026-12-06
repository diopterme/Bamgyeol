//! 여러 파일이 같이 쓰는 작은 도구
use std::collections::hash_map::DefaultHasher;
use std::hash::Hasher;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, MutexGuard, OnceLock, PoisonError};

/// 잠금 — 쥔 스레드가 패닉했어도 값을 그대로 씀. 한 번의 패닉으로 앱·서버를 다시 켤 때까지 모든 명령이 실패하지 않게
pub fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(PoisonError::into_inner)
}

/// 옆 이름(<파일>.part)에 다 쓴 뒤 바꿔 끼움 → 쓰다 끊겨도(드라이브가 참·꺼짐) 반쪽 파일이 제 이름으로 남지 않음
pub fn write_atomic(file: &Path, write: impl FnOnce(&Path) -> Result<(), String>) -> Result<(), String> {
    let mut part = file.as_os_str().to_owned();
    part.push(".part");
    let part = PathBuf::from(part);
    let res = write(&part).and_then(|_| std::fs::rename(&part, file).map_err(|e| format!("{}: {e}", file.display())));
    if res.is_err() {
        let _ = std::fs::remove_file(&part);
    }
    res
}

/// 바이트를 write_atomic 으로
pub fn write_bytes(file: &Path, bytes: &[u8]) -> Result<(), String> {
    write_atomic(file, |p| std::fs::write(p, bytes).map_err(|e| format!("{}: {e}", p.display())))
}

/// 값으로 짓는 파일 이름용 해시(같은 값 = 같은 이름). 판이 바뀌어 값이 달라져도 캐시를 못 찾아 다시 만들 뿐
pub fn hash_with(feed: impl FnOnce(&mut DefaultHasher)) -> u64 {
    let mut h = DefaultHasher::new();
    feed(&mut h);
    h.finish()
}

static LOG: OnceLock<PathBuf> = OnceLock::new();

/// 알림 글을 남길 파일(앱 = app.log, 서버 = server.log, 앱 자료 폴더). 시작할 때 한 번
pub fn set_log(file: PathBuf) {
    let _ = LOG.set(file);
}

/// 진단 글: 터미널 + 알림 파일. 윈도우 앱은 까만 창이 없어 파일에만 남음
pub fn say(msg: &str) {
    eprintln!("{msg}");
    if let Some(Ok(mut f)) = LOG.get().map(|p| std::fs::OpenOptions::new().create(true).append(true).open(p)) {
        let _ = writeln!(f, "{msg}");
    }
}

/// 바이트 응답: 앞에 머리 값들(u32 LE 하나씩) + 몸통. 화면 api.ts 가 같은 차례로 읽음
pub fn framed(head: &[usize], body: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(head.len() * 4 + body.len());
    for &v in head {
        out.extend((v as u32).to_le_bytes());
    }
    out.extend_from_slice(body);
    out
}
