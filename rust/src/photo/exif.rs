//! 촬영 정보 복사(exiftool)
use std::io::Write;
use std::path::Path;
use std::process::Stdio;

use crate::engine::Result;
use crate::lang::tr;

use super::{run, TOOL_ERROR_CHARS};

// -m: JXL은 상자 형식으로 감싼다는 가벼운 알림을 오류로 보지 않게
const EXIF_ARGS: [&str; 4] = ["-q", "-m", "-overwrite_original", "-TagsFromFile"];
const EXIF_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(120); // 한 장 복사(보통 1초 안)가 이만큼 넘으면 멈춘 것

/// 촬영 정보 복사용 exiftool 하나를 저장 일꾼(스레드)마다 띄워 두고 명령만 보냄(-stay_open): 장마다 새로 띄우는 것보다 훨씬 빠름.
/// 띄우기·주고받기가 안 되면 그 장은 한 번 쓰고 끝나는 exiftool 로.
struct ExifTool {
    child: std::sync::Arc<std::sync::Mutex<std::process::Child>>, // 시간 넘기면 지켜보는 스레드가 끔
    stdin: std::process::ChildStdin,
    out: std::io::BufReader<std::process::ChildStdout>,
    // 오류 쪽은 따로 스레드가 줄마다 읽어 넘김: 결과 쪽 {ready} 를 기다리는 동안 오류 글이 관을 채우면 exiftool 이 멈춤
    err: std::sync::mpsc::Receiver<String>,
}

impl ExifTool {
    fn start() -> std::io::Result<Self> {
        let mut child = crate::command("exiftool")
            .args(["-stay_open", "True", "-@", "-"])
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()?;
        let (Some(stdin), Some(out), Some(err)) = (child.stdin.take(), child.stdout.take(), child.stderr.take()) else {
            let _ = child.kill();
            return Err(std::io::Error::other(tr("exiftool 연결 실패", "Could not connect to exiftool")));
        };
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            use std::io::BufRead;
            for line in std::io::BufReader::new(err).lines() {
                let Ok(line) = line else { return };
                if tx.send(line).is_err() {
                    return;
                }
            }
        });
        let tool = ExifTool {
            stdin,
            out: std::io::BufReader::new(out),
            err: rx,
            child: std::sync::Arc::new(std::sync::Mutex::new(child)),
        };
        EXIFTOOLS.lock().unwrap().push(std::sync::Arc::downgrade(&tool.child));
        Ok(tool)
    }

    /// 명령 하나. Ok(오류 줄) — 비면 성공. 끝 표시는 처리가 끝난 뒤 찍는 -echo3(결과 쪽 {ready})·-echo4(오류 쪽 {done}) —
    /// -q 면 exiftool 이 스스로 찍는 {ready} 가 안 나옴
    fn copy(&mut self, from: &Path, to: &Path) -> std::io::Result<String> {
        let mut cmd = String::new();
        if cfg!(windows) {
            cmd.push_str("-charset\nfilename=utf8\n"); // 인자 파일 속 이름은 UTF-8
        }
        for a in EXIF_ARGS {
            cmd.push_str(a);
            cmd.push('\n');
        }
        cmd.push_str(&format!(
            "{}\n-EXIF:all\n{}\n-echo3\n{{ready}}\n-echo4\n{{done}}\n-execute\n",
            from.display(),
            to.display()
        ));
        self.stdin.write_all(cmd.as_bytes())?;
        self.stdin.flush()?;
        // 답이 안 오면 끄기 → 읽던 줄이 끝(EOF)을 받아 아래가 오류로 빠져나옴
        let (done, wait) = std::sync::mpsc::channel::<()>();
        let child = self.child.clone();
        let timed_out = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false));
        let flag = timed_out.clone();
        std::thread::spawn(move || {
            if wait.recv_timeout(EXIF_TIMEOUT) == Err(std::sync::mpsc::RecvTimeoutError::Timeout) {
                flag.store(true, std::sync::atomic::Ordering::SeqCst);
                let _ = child.lock().unwrap().kill();
            }
        });
        let r = self.exchange();
        drop(done);
        if timed_out.load(std::sync::atomic::Ordering::SeqCst) {
            return Err(std::io::Error::new(
                std::io::ErrorKind::TimedOut,
                tr("exiftool 이 답하지 않습니다", "exiftool is not responding"),
            ));
        }
        r
    }

    fn exchange(&mut self) -> std::io::Result<String> {
        let ended = || std::io::Error::other(tr("exiftool 이 끝났습니다", "exiftool exited"));
        let mut line = String::new();
        loop {
            line.clear();
            if std::io::BufRead::read_line(&mut self.out, &mut line)? == 0 {
                return Err(ended());
            }
            if line.trim_end() == "{ready}" {
                break;
            }
        }
        // 알림(Warning: …, -m 이라 실패 아님 — 예: JXL 을 상자 형식으로 감쌈)은 빼고 오류 줄만
        let mut errors = Vec::new();
        loop {
            let l = self.err.recv().map_err(|_| ended())?;
            if l.trim_end() == "{done}" {
                return Ok(errors.join("\n"));
            }
            if l.starts_with("Error") {
                errors.push(l);
            }
        }
    }
}

/// 끝내라고 한 뒤 이만큼 안 끝나면 끔(멈춘 exiftool 때문에 저장 일꾼이 안 끝나지 않게)
const EXIF_EXIT_WAIT: std::time::Duration = std::time::Duration::from_secs(10);

impl Drop for ExifTool {
    fn drop(&mut self) {
        let _ = self.stdin.write_all(b"-stay_open\nFalse\n");
        let _ = self.stdin.flush();
        let Ok(mut c) = self.child.lock() else { return };
        let until = std::time::Instant::now() + EXIF_EXIT_WAIT;
        while let Ok(None) = c.try_wait() {
            if std::time::Instant::now() >= until {
                let _ = c.kill();
                let _ = c.wait();
                return;
            }
            std::thread::sleep(std::time::Duration::from_millis(20));
        }
    }
}

thread_local! {
    static EXIF: std::cell::RefCell<Option<ExifTool>> = const { std::cell::RefCell::new(None) };
}

type ExifChild = std::sync::Weak<std::sync::Mutex<std::process::Child>>;
static EXIFTOOLS: std::sync::Mutex<Vec<ExifChild>> = std::sync::Mutex::new(Vec::new());

/// 멈춤으로 process::exit 하기 전에: 일꾼마다 띄운 exiftool 은 Drop 이 안 돌아 남음 — -stay_open 이라 입력이 닫혀도
/// 안 끝나고, 윈도우에선 물려받은 출력 연결을 쥐고 있어 앱이 끝을 못 봄(화면이 "멈추는 중" 에서 안 넘어감)
pub fn kill_exiftools() {
    let Ok(list) = EXIFTOOLS.lock() else { return };
    for c in list.iter().filter_map(std::sync::Weak::upgrade) {
        // 잠겨 있으면 Drop 이 -stay_open False 를 보내고 끝나길 기다리는 중 = 스스로 끝남
        if let Ok(mut c) = c.try_lock() {
            let _ = c.kill();
        }
    }
}

pub(super) fn copy_exif(from: &Path, to: &Path) -> Result<()> {
    // 도구가 아예 없으면 화소는 그대로 저장하고 촬영 정보만 뺌(촬영 정보 때문에 사진 저장 전체를 멈추지 않음) — 한 번만 알림
    static HAVE: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    if !*HAVE.get_or_init(|| {
        let ok = crate::command("exiftool").arg("-ver").output().is_ok();
        if !ok {
            let note = serde_json::json!({"ev": "note", "text": tr("촬영 정보 복사 도구가 없어 사진을 촬영 정보 없이 저장합니다", "The EXIF copy tool is missing, so photos are saved without EXIF")});
            // 조각 프로세스는 기계용 줄을 stdout 에(본 프로세스가 화면으로 넘김)
            if crate::progress::lines() {
                println!("{note}");
            } else {
                crate::progress::say(tr("exiftool 이 없어 촬영 정보 없이 저장합니다", "exiftool not found, saving without EXIF"), note);
            }
        }
        ok
    }) {
        return Ok(());
    }
    let got = EXIF.with(|slot| {
        let mut slot = slot.borrow_mut();
        if slot.is_none() {
            *slot = ExifTool::start().ok();
        }
        let r = slot.as_mut().map(|e| e.copy(from, to));
        if !matches!(r, Some(Ok(_))) {
            *slot = None; // 망가진 것은 버림(다음 장에 새로)
        }
        r
    });
    match got {
        // 멈춘 것은 새로 띄워 다시 해도 또 멈출 수 있음 → 바로 알림
        Some(Err(e)) if e.kind() == std::io::ErrorKind::TimedOut => Err(crate::t!(
            "촬영 정보 복사가 {}초 넘게 끝나지 않았습니다: {}",
            "Copying EXIF did not finish within {} s: {}",
            EXIF_TIMEOUT.as_secs(),
            from.display()
        )),
        Some(Ok(e)) if e.is_empty() => Ok(()),
        Some(Ok(e)) => {
            Err(crate::t!("exiftool 실패: {}", "exiftool failed: {}", crate::tool_error_tail(e.as_bytes(), TOOL_ERROR_CHARS)))
        }
        _ => run(crate::command("exiftool").args(EXIF_ARGS).arg(from).arg("-EXIF:all").arg(to), "exiftool").map(|_| ()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::photo::write::write_tiff;

    #[test]
    fn exif_copy_kept_open() {
        // 띄워 둔 exiftool 로 여러 번 + 실패한 장 뒤에도 다음 장은 됨(exiftool 이 없으면 건너뜀)
        if crate::command("exiftool").arg("-ver").output().is_err() {
            return;
        }
        let dir = std::env::temp_dir();
        let p = |n: &str| dir.join(format!("vn_exif_{}_{n}.tif", std::process::id()));
        let px = vec![1000u16; 4 * 4 * 3];
        for n in ["src", "a", "b"] {
            write_tiff(&p(n), &px, 4, 4, 16, b"icc").unwrap();
        }
        run(crate::command("exiftool").args(["-q", "-overwrite_original", "-EXIF:Model=VNTEST"]).arg(p("src")), "exiftool")
            .unwrap();
        copy_exif(&p("src"), &p("a")).unwrap();
        assert!(copy_exif(&p("src"), &dir.join("vn_no_such_dir/x.tif")).is_err());
        copy_exif(&p("src"), &p("b")).unwrap();
        for n in ["a", "b"] {
            let out = run(crate::command("exiftool").args(["-s3", "-Model"]).arg(p(n)), "exiftool").unwrap();
            assert_eq!(String::from_utf8_lossy(&out).trim(), "VNTEST");
        }
        for n in ["src", "a", "b"] {
            let _ = std::fs::remove_file(p(n));
        }
    }
}
