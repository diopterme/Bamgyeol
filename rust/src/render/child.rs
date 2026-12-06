//! 분석·조각 자식 프로세스: 띄우기·출력 옮기기·실패 까닭 읽기
use std::fs::File;
use std::io::{BufRead, BufReader, Write};
use std::process::{Child, ChildStdin, ChildStdout, Command, ExitStatus, Stdio};
use std::sync::mpsc::{channel, Sender};

use serde_json::json;

use crate::engine::{self, Result, Settings};
use crate::lang::tr;
use crate::media::{self, MediaInfo};
use crate::progress::{self, say};

use super::all::user_threads;
use super::analyze::AnalyzeFiles;
use super::io;
use super::plan::chunk_on_gpu;

/// 이 실행 파일로 분석·조각 단계 띄우기: 원본 정보·GPU 켬/끔은 늘 넘김
pub(super) fn step_cmd(step: &str, path: &str, info: &MediaInfo, out: &str, on_gpu: bool) -> Result<Command> {
    let exe = io(std::env::current_exe(), tr("실행 파일 위치", "Executable location"))?;
    let mut c = crate::command(exe);
    c.args([step, path, out, "--info", &media::info_arg(path, info), "--gpu", if on_gpu { "1" } else { "0" }]);
    Ok(c)
}

/// 조각·분석 프로세스 띄우기: 입력은 본 프로세스가 쥐고 있음(닫히면 그쪽이 스스로 끝남 = 멈춤·본 프로세스 죽음 대비)
pub(super) fn spawn_watched(mut c: Command) -> Result<(Child, ChildStdin)> {
    let mut child = io(c.arg("--watch-stdin").stdin(Stdio::piped()).spawn(), tr("실행", "Launch"))?;
    let keep = child.stdin.take().ok_or(tr("입력 연결 실패", "Could not connect input"))?;
    Ok((child, keep))
}

/// 조각의 출력 줄을 기록 파일로 옮기고, 기계용 줄({…})은 본 프로세스로
pub(super) fn relay(out: ChildStdout, mut log: File, tx: Sender<serde_json::Value>) {
    for line in BufReader::new(out).lines() {
        let Ok(line) = line else { break };
        if let Err(e) = writeln!(log, "{line}") {
            eprintln!("{}", crate::t!("조각 기록 쓰기 실패: {e}", "Could not write chunk log: {e}"));
        }
        if line.starts_with('{') {
            if let Ok(v) = serde_json::from_str(&line) {
                let _ = tx.send(v);
            }
        }
    }
}

pub(super) fn analyze_step(path: &str, info: &MediaInfo, out: &str, s: &Settings, files: &AnalyzeFiles) -> Result<()> {
    say("", json!({"ev": "stage", "stage": "analyze"}));
    let mut c = step_cmd("analyze", path, info, out, chunk_on_gpu(s, false))?;
    for (flag, v) in [
        ("--lumas", &files.lumas),
        ("--lumas-out", &files.lumas_out),
        ("--sky", &files.sky),
        ("--sky-motion", &files.sky_motion),
        ("--steady", &files.steady),
    ] {
        if let Some(p) = v {
            c.args([flag, p]);
        }
    }
    if let Some(n) = user_threads() {
        c.args(["--threads", &n.to_string()]);
    }
    let log = format!("{out}/analyze.log");
    let mut pass = None;
    if progress::json() {
        // 기계용 출력에 사람용 글이 섞이지 않게: 글은 기록 파일로, 기계용 줄(훑은 장 수)은 화면으로
        let f = io(File::create(&log), tr("분석 기록 파일", "Analysis log file"))?;
        c.arg("--progress-lines")
            .stdout(Stdio::piped())
            .stderr(Stdio::from(io(f.try_clone(), tr("분석 기록 파일", "Analysis log file"))?));
        pass = Some(f);
    }
    // 따로 프로세스로: 끝나면 메모리를 운영체제에 다 돌려줌
    let (mut child, keep) = spawn_watched(c)?;
    if let Some(f) = pass {
        let (cout, (tx, rx)) =
            (child.stdout.take().ok_or(tr("분석 출력 연결 실패", "Could not connect analysis output"))?, channel());
        let relayed = std::thread::spawn(move || relay(cout, f, tx));
        for ev in rx {
            say("", ev);
        }
        let _ = relayed.join();
    }
    let st = io(child.wait(), tr("분석 실행", "Running analysis"))?;
    drop(keep);
    if !st.success() {
        return Err(if progress::json() {
            failed(tr("분석 실패", "Analysis failed"), &log, &st)
        } else {
            tr("분석 실패", "Analysis failed").into()
        });
    }
    Ok(())
}

/// 신호 9(SIGKILL)로 끝남 — 맥 메모리 바닥(jetsam) 또는 누가 강제로 끔
fn killed(st: &ExitStatus) -> bool {
    #[cfg(unix)]
    {
        use std::os::unix::process::ExitStatusExt;
        st.signal() == Some(9)
    }
    #[cfg(not(unix))]
    {
        let _ = st;
        false
    }
}

/// 자식 프로세스 실패 문구: 기록 파일 끝의 "오류: …"(진짜 까닭, 여러 줄일 수 있음 — ffmpeg 글)을 앞에, 기록 자리는 뒤에.
/// 화면엔 이 글만 뜸 — 자리만 주면 사용자가 "사진 크기가 다릅니다" 같은 까닭을 못 봄.
pub(super) fn failed(what: &str, log: &str, st: &ExitStatus) -> String {
    let text = std::fs::read(log).map(|t| String::from_utf8_lossy(&t).into_owned()).unwrap_or_default();
    let lines: Vec<&str> = text.lines().collect();
    let Some(at) = lines.iter().rposition(|l| l.trim_start().starts_with("오류:")) else {
        // 글을 남기지 못하고 끝남(강제 종료·충돌): 끝난 상태라도
        let hint = if killed(st) {
            tr(" — 메모리가 모자라 운영체제가 끝냈을 수 있습니다", " (the system may have ended it for lack of memory)")
        } else {
            ""
        };
        return crate::t!("{what}: 비정상 종료({st}){hint} (기록 {log})", "{what}: ended abnormally ({st}){hint} (log {log})");
    };
    let why: Vec<&str> = lines[at..].iter().map(|l| l.trim()).filter(|l| !l.is_empty() && !l.starts_with('{')).collect();
    let why = why.join(" / ");
    crate::t!("{what}: {} (기록 {log})", "{what}: {} (log {log})", why.trim_start_matches("오류:").trim())
}

/// 조각이 메모리가 모자라 실패했나
pub(super) struct OutOfMemory {
    pub gpu: bool, // 그래픽 카드 메모리(CUDA·Metal)
    pub any: bool, // 호스트든 GPU 든
}

/// 조각 기록 글(마지막 "오류:" 부터)과 끝난 상태로 메모리 부족을 가림
pub(super) fn out_of_memory(text: &str, st: &ExitStatus) -> OutOfMemory {
    let gpu = text.contains(engine::GPU_OOM_MARK);
    // 호스트 메모리: libc++ "bad_alloc", MSVC "bad allocation", djxl 은 버퍼를 못 잡으면 "Failed to create image frame".
    // 맥은 메모리가 바닥나면 운영체제가 신호 9 로 끝냄(글 없음) → 이것도 메모리 부족으로
    let any =
        gpu || killed(st) || ["bad_alloc", "bad allocation", "Failed to create image frame"].iter().any(|k| text.contains(k));
    OutOfMemory { gpu, any }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// 실패 문구에 기록 끝 "오류:" 줄(까닭)이 붙음, 없으면 기록 자리만
    #[test]
    fn failed_shows_reason() {
        #[cfg(unix)]
        let st = {
            use std::os::unix::process::ExitStatusExt;
            std::process::ExitStatus::from_raw(1 << 8)
        };
        #[cfg(windows)]
        let st = {
            use std::os::windows::process::ExitStatusExt;
            std::process::ExitStatus::from_raw(1)
        };
        let dir = std::env::temp_dir().join(format!("vn_failed_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let log = dir.join("a.log").to_string_lossy().into_owned();
        std::fs::write(&log, "{\"ev\":\"scan\"}\n오류: 사진 크기가 다릅니다\n").unwrap();
        assert_eq!(failed("분석 실패", &log, &st), format!("분석 실패: 사진 크기가 다릅니다 (기록 {log})"));
        // ffmpeg 오류는 여러 줄: 까닭 줄까지 이어 붙임(기계용 줄은 뺌)
        std::fs::write(
            &log,
            "장 3\n오류: 저장 쓰기 실패 — ffmpeg: [libx264] height not divisible by 2\n{\"ev\":\"x\"}\nCould not open encoder\n",
        )
        .unwrap();
        assert_eq!(
            failed("조각 0 실패", &log, &st),
            format!(
                "조각 0 실패: 저장 쓰기 실패 — ffmpeg: [libx264] height not divisible by 2 / Could not open encoder (기록 {log})"
            )
        );
        std::fs::write(&log, "장 3\n").unwrap();
        assert_eq!(failed("분석 실패", &log, &st), format!("분석 실패: 비정상 종료({st}) (기록 {log})"));
        let _ = std::fs::remove_dir_all(&dir);
    }
}
