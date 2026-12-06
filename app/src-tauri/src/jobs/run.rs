//! 뒤에서 도는 일꾼: vn-render 띄우기·진행 줄 읽기·끝 상태, 앞 작업 분석 다시 쓰기
use std::io::{BufRead, BufReader};
use std::path::{Path, PathBuf};
use std::process::{ChildStdin, ChildStdout, ExitStatus, Stdio};
use std::sync::{Arc, PoisonError};
use std::time::{Duration, Instant};

use serde_json::Value;

use super::cmdline::analysis_key;
use super::{renderer_exe, send_stop, Job, Jobs};
use crate::util::{lock, say};

const EMIT_EVERY: Duration = Duration::from_millis(400); // 장 소식은 이만큼마다만 화면에

/// 오류 소식 없이 끝났을 때 화면 글: 맥은 메모리가 바닥나면 운영체제가 신호로 끔(종료 코드 없음)
pub(super) fn end_reason(status: Option<std::process::ExitStatus>) -> String {
    #[cfg(unix)]
    if let Some(sig) = status.and_then(|s| std::os::unix::process::ExitStatusExt::signal(&s)) {
        return vn::t!(
            "강제로 끝났습니다(신호 {sig}) — 메모리가 모자랐거나 다른 프로그램이 끝냈을 수 있습니다",
            "Force-stopped (signal {sig}). It may have run out of memory, or another program ended it"
        );
    }
    match status.and_then(|s| s.code()) {
        Some(c) => vn::t!("실패(종료 코드 {c})", "Failed (exit code {c})"),
        None => vn::lang::tr("실패(종료 상태를 모름)", "Failed (exit status unknown)").into(),
    }
}

/// 조각 기록(.done)에서 데우기(앞 5장) 뺀 장당 초의 평균 — 속도 재기 숫자
fn steady_sec_per_frame(out: &str) -> Option<f64> {
    let v: Vec<f64> = std::fs::read_dir(format!("{out}/chunks"))
        .ok()?
        .flatten()
        .filter(|e| e.path().extension().is_some_and(|x| x == "done"))
        .filter_map(|e| serde_json::from_slice::<Value>(&std::fs::read(e.path()).ok()?).ok())
        .filter_map(|d| d["stable_sec_per_frame"].as_f64().or(d["sec_per_frame"].as_f64()))
        .collect();
    (!v.is_empty()).then(|| v.iter().sum::<f64>() / v.len() as f64)
}

/// 진행 줄에서 모은 끝 상태 재료
#[derive(Default)]
struct Ended {
    error: String,
    stopped: bool,
}

impl Jobs {
    /// 뒤에서 늘 도는 일꾼: 기다리는 맨 앞 작업을 돌림. changed() = 화면에 알림
    pub fn run(self: Arc<Self>, changed: impl Fn(Vec<Job>) + Send + 'static) {
        std::thread::spawn(move || loop {
            let job = {
                let mut q = lock(&self.q);
                loop {
                    if let Some(i) = q.jobs.iter().position(|j| j.state == "wait") {
                        q.jobs[i].state = "run".into();
                        q.jobs[i].message = vn::lang::tr("시작하는 중…", "Starting…").into();
                        break q.jobs[i].clone();
                    }
                    q = self.wake.wait(q).unwrap_or_else(PoisonError::into_inner);
                }
            };
            changed(self.list());
            let (mut state, mut msg) = self.run_one(&job, &changed);
            if state == "done" {
                self.keep_analysis(&job); // 다음 작업(같은 원본·구간·깜빡임 손잡이)이 분석을 건너뛰게
            }
            if state == "done" && job.kind.is_none() && job.dest.is_some() {
                if let Err(e) = self.finalize(job.id) {
                    // 다른 드라이브로 옮기면 복사 → 결과 자리 드라이브가 찰 수 있음
                    let at = job.dest.as_deref().and_then(|d| Path::new(d).parent()).map(|d| d.to_string_lossy().into_owned());
                    msg = if vn::disk::is_full_text(&e) {
                        vn::disk::full_msg(at.as_deref().unwrap_or(&job.out), None)
                    } else {
                        vn::t!(
                            "결과 옮기기 실패(작업 폴더 {}에 남음): {e}",
                            "Couldn't move the result (left in job folder {}): {e}",
                            job.out
                        )
                    };
                    state = "failed".into();
                }
            }
            {
                let mut q = lock(&self.q);
                q.stdin = None;
                q.stop_asked = None;
                if let Some(j) = q.jobs.iter_mut().find(|j| j.id == job.id) {
                    j.state = state;
                    j.message = msg;
                }
                self.save(&q);
            }
            changed(self.list());
        });
    }

    fn run_one(&self, job: &Job, changed: &impl Fn(Vec<Job>)) -> (String, String) {
        if let Err(e) = std::fs::create_dir_all(&job.out) {
            return ("failed".into(), vn::t!("저장할 곳을 만들 수 없습니다: {e}", "Couldn't create the destination: {e}"));
        }
        self.reuse_analysis(job);
        let log = PathBuf::from(&job.out).join("app_render.log");
        let err_out = std::fs::File::create(&log).map(Stdio::from).unwrap_or(Stdio::null());
        let mut child = match self.command(job).stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(err_out).spawn() {
            Ok(c) => c,
            Err(e) => {
                return (
                    "failed".into(),
                    vn::t!(
                        "vn-render 를 띄울 수 없습니다({}): {e}",
                        "Couldn't start vn-render ({}): {e}",
                        renderer_exe().display()
                    ),
                )
            }
        };
        self.attach_stdin(job.id, child.stdin.take());
        let end = self.follow(job, child.stdout.take(), changed);
        let status = child.wait().ok();
        // 끝났으니 입력 연결을 바로 놓음 — 결과를 옮기는 동안 멈춤을 누르면 끊긴 연결에 써 "Broken pipe" 오류가 남
        lock(&self.q).stdin = None;
        end_state(status, end, &log)
    }

    /// 멈춤을 보낼 입력 연결을 걸어 둠. 뜨기 전에 누른 멈춤이 있으면 바로 보냄
    fn attach_stdin(&self, id: u64, stdin: Option<ChildStdin>) {
        let mut q = lock(&self.q);
        q.stdin = stdin.map(|s| (id, s));
        if q.stop_asked == Some(id) {
            if let Some((_, pipe)) = q.stdin.as_mut() {
                let _ = send_stop(pipe); // 못 보내면 vn-render 가 이미 끝나는 중 — 끝 상태로 정해짐
            }
        }
    }

    /// vn-render 진행 줄을 끝까지 읽어 작업에 반영하고 화면에 알림(장 소식은 EMIT_EVERY 마다만)
    fn follow(&self, job: &Job, out: Option<ChildStdout>, changed: &impl Fn(Vec<Job>)) -> Ended {
        let mut end = Ended::default();
        let Some(out) = out else { return end };
        let mut last_emit = Instant::now() - EMIT_EVERY;
        for line in BufReader::new(out).lines() {
            let Ok(line) = line else { break };
            let Ok(ev) = serde_json::from_str::<Value>(&line) else { continue };
            let kind = ev["ev"].as_str().unwrap_or("").to_string();
            {
                let mut q = lock(&self.q);
                let Some(j) = q.jobs.iter_mut().find(|j| j.id == job.id) else { continue };
                apply_event(j, &kind, &ev, &mut end);
            }
            if kind != "frame" || last_emit.elapsed() >= EMIT_EVERY {
                changed(self.list());
                last_emit = Instant::now();
            }
        }
        end
    }

    /// 끝난 작업의 분석 폴더 → analysis_cache/<열쇠>(가장 최근 하나만)
    fn keep_analysis(&self, job: &Job) {
        let (Some(key), from) = (analysis_key(job), PathBuf::from(&job.out).join("analysis")) else { return };
        if !from.join("meta.json").is_file() {
            return;
        }
        let root = self.data.join("analysis_cache");
        let _ = std::fs::remove_dir_all(&root);
        let to = root.join(&key);
        if let Err(e) = copy_dir(&from, &to) {
            say(&format!("분석 결과 남기기 실패(다음 작업이 다시 훑음): {e}"));
            let _ = std::fs::remove_dir_all(&root);
        }
    }

    /// 같은 열쇠 분석이 남아 있으면 작업 폴더에 넣음(렌더는 meta.json 이 있으면 분석을 건너뜀)
    fn reuse_analysis(&self, job: &Job) {
        let Some(key) = analysis_key(job) else { return };
        let (from, to) = (self.data.join("analysis_cache").join(&key), PathBuf::from(&job.out).join("analysis"));
        if !from.join("meta.json").is_file() || to.join("meta.json").is_file() {
            return;
        }
        // meta.json 을 맨 끝에 넣어, 복사가 끊겨도 렌더가 반쪽 분석을 쓰지 않음
        let tmp = PathBuf::from(&job.out).join("analysis.part");
        let _ = std::fs::remove_dir_all(&tmp);
        match copy_dir(&from, &tmp).and_then(|_| std::fs::rename(&tmp, &to)) {
            Ok(()) => say(&format!("작업 {}: 앞 작업 분석을 그대로 씀", job.id)),
            Err(e) => {
                say(&format!("앞 작업 분석 넣기 실패(다시 훑음): {e}"));
                let _ = std::fs::remove_dir_all(&tmp);
            }
        }
    }
}

/// 진행 줄 하나(kind = ev 값)를 작업에 반영
fn apply_event(j: &mut Job, kind: &str, ev: &Value, end: &mut Ended) {
    if !j.progress.is_object() {
        j.progress = Value::Object(Default::default());
    }
    match kind {
        "start" | "frame" | "plan" | "device" | "chunk" | "disk" => {
            for (k, v) in ev.as_object().into_iter().flatten() {
                if k != "ev" && k != "state" {
                    j.progress[k] = v.clone();
                }
            }
            if kind == "frame" {
                j.message.clear();
            }
        }
        "stage" => {
            j.progress["stage"] = ev["stage"].clone();
            j.message = stage_text(ev["stage"].as_str()).into();
        }
        "scan" => j.message = scan_text(ev),
        "pass" => {
            j.progress["pass"] = ev["pass"].clone();
            j.progress["passes"] = ev["passes"].clone();
        }
        "note" => j.message = ev["text"].as_str().unwrap_or("").into(),
        "done" => apply_done(j, ev),
        "error" => end.error = ev["text"].as_str().unwrap_or("").into(),
        "stopped" => end.stopped = true,
        _ => {}
    }
}

fn stage_text(stage: Option<&str>) -> &'static str {
    match stage {
        Some("analyze") => vn::lang::tr("훑는 중(깜빡임·하늘)…", "Scanning (flicker, sky)…"),
        Some("concat") => vn::lang::tr("조각 이어 붙이는 중…", "Joining chunks…"),
        Some("trails") => vn::lang::tr("별 궤적 쌓는 중…", "Building star trails…"),
        _ => "",
    }
}

fn scan_text(ev: &Value) -> String {
    let (done, total) = (ev["done"].as_u64().unwrap_or(0), ev["total"].as_u64().unwrap_or(0));
    if done >= total {
        return vn::lang::tr("훑기 끝 — 깜빡임·하늘 계산 중…", "Scan done. Computing flicker and sky…").into();
    }
    let left = (ev["eta_sec"].as_f64().unwrap_or(0.0) / 60.0).round().max(1.0);
    vn::t!(
        "훑는 중(깜빡임·하늘) {done}/{total}장 · 남은 약 {left}분",
        "Scanning (flicker, sky) {done}/{total} frames · about {left} min left"
    )
}

fn apply_done(j: &mut Job, ev: &Value) {
    j.output = ev["output"].as_str().map(String::from);
    for k in ["after", "before", "trails", "trails_still", "trails_sdr", "video"] {
        j.progress[k] = ev[k].clone();
    }
    if let Some(spf) = steady_sec_per_frame(&j.out) {
        j.progress["steady_sec_per_frame"] = spf.into();
    }
}

/// 끝 상태(상태, 화면 글)
fn end_state(status: Option<ExitStatus>, end: Ended, log: &Path) -> (String, String) {
    match status.and_then(|s| s.code()) {
        Some(0) => ("done".into(), String::new()),
        // 멈춤은 vn-render 가 "stopped" 를 알렸을 때만 — 종료 코드 3 은 윈도우에서 다른 비정상 종료(abort 등)와 겹칠 수 있음
        Some(vn::progress::STOPPED_CODE) if end.stopped => ("paused".into(), String::new()),
        _ if !end.error.is_empty() => ("failed".into(), end.error),
        _ => ("failed".into(), format!("{} — {}", end_reason(status), log.display())),
    }
}

/// 폴더 통째 복사(분석 폴더 = 파일 몇 개, 하위 폴더 없음)
fn copy_dir(from: &Path, to: &Path) -> std::io::Result<()> {
    std::fs::create_dir_all(to)?;
    for e in std::fs::read_dir(from)? {
        let e = e?;
        if e.file_type()?.is_file() {
            std::fs::copy(e.path(), to.join(e.file_name()))?;
        }
    }
    Ok(())
}
