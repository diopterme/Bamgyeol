//! 작업 줄: 하나씩 차례로 vn-render 를 따로 띄워 돌림(미디어 인코더처럼). 진행은 vn-render --progress json 줄.
//! 멈춤 = 입력에 "stop" → 끝난 조각까지 남고 다시 돌리면 이어함. 앱이 꺼지면 입력이 닫혀 vn-render 도 멈춤.
mod cmdline;
mod finish;
mod run;
#[cfg(test)]
mod tests;

use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::ChildStdin;
use std::sync::{Arc, Condvar, Mutex};

use serde::{Deserialize, Serialize};
use serde_json::Value;

use crate::util::{lock, say, write_bytes};
pub use cmdline::{lumas_file, prune_lumas};
use finish::unique_path;

#[derive(Clone, Serialize, Deserialize)]
pub struct Job {
    pub id: u64,
    pub name: String,
    pub src: String,
    pub out: String, // vn-render 작업 폴더(조각·기록·미리보기). 완성본 작업은 결과 옆 숨김 폴더 WORK_DIR/jobN, 끝나면 지움
    #[serde(default)]
    pub dest: Option<String>, // 결과 자리: 영상 = 원본 옆 파일 하나, 사진 묶음 = 원본 옆 폴더(사진만)
    #[serde(default)]
    pub moving_to: Option<String>, // 결과 옮기기를 시작한 실제 자리 — 중간에 실패하고 이어가면 여기로 마저 옮김("_2" 로 갈리지 않게)
    pub settings: Value,
    pub summary: String,
    #[serde(default)]
    pub format: Option<String>,
    #[serde(default)]
    pub mem_gb: Option<f64>,
    #[serde(default)]
    pub workers: Option<usize>,
    #[serde(default)]
    pub strip_from: Option<f64>,
    #[serde(default)]
    pub threads: Option<usize>,
    #[serde(default)]
    pub video: Option<String>, // 영상 저장 형식 prores / hevc / h264(None = ProRes)
    #[serde(default)]
    pub video_bits: Option<u32>,
    #[serde(default)]
    pub video_color: Option<String>, // 영상 색·밝기 직접 고르기(None = 원본 따라)
    #[serde(default)]
    pub video_tone: Option<String>,
    #[serde(default)]
    pub video_profile: Option<String>, // 영상 프로파일·화질(None = vn-render 기본)
    #[serde(default)]
    pub video_crf: Option<u32>,
    #[serde(default)]
    pub noise: Option<String>, // 손으로 잰 노이즈 기록 JSON(vn-render --noise)
    #[serde(default)]
    pub lumas: Option<String>, // "밝기 먼저 훑기" 해 둔 작은 밝기(vn-render --lumas) — 렌더가 다시 안 훑음
    #[serde(default)]
    pub sky: Option<String>, // 준비 탭에서 손으로 고친 하늘 본(vn-render --sky)
    #[serde(default)]
    pub sky_motion: Option<String>, // 준비 탭에서 잰 하늘 움직임(vn-render --sky-motion, 설정 sky_hold)
    #[serde(default)]
    pub steady: Option<String>, // 미리보기가 쓴 제자리 물체(vn-render --steady) — 완성본도 같은 것
    #[serde(default)]
    pub trails: Option<String>, // 별 궤적: "all" / 최근 N장 "N"(None = 노이즈 지우기만)
    #[serde(default)]
    pub trails_gap: Option<bool>, // 사진 별 궤적: 사진 사이 끊긴 점선 이어 주기(None = vn-render 기본 = 이어 줌)
    #[serde(default)]
    pub video_only: bool, // 사진 묶음을 사진 없이 영상만(형식 = video)
    #[serde(default)]
    pub photo_color: Option<String>, // 사진 저장 색·밝기·비트 직접 고르기(None = 원본 따라 자동)
    #[serde(default)]
    pub photo_tone: Option<String>,
    #[serde(default)]
    pub photo_bits: Option<u32>,
    #[serde(default)]
    pub start: Option<usize>, // 구간만(시험·속도 재기)
    #[serde(default)]
    pub count: Option<usize>,
    #[serde(default)]
    pub kind: Option<String>, // None = 완성본 / "test" = 구간 시험 / "speed" = 속도 재기(앱 자료 폴더에 만들고 버림)
    #[serde(default = "wait")]
    pub state: String, // wait / run / paused / done / failed
    #[serde(default)]
    pub progress: Value, // 마지막 진행 소식(done·total·sec_per_frame·eta_sec·chunks·chunks_left·thumb·stage)
    #[serde(default)]
    pub message: String,
    #[serde(default)]
    pub output: Option<String>,
}

fn wait() -> String {
    "wait".into()
}

#[derive(Default)]
pub struct Queue {
    pub jobs: Vec<Job>,
    next_id: u64,
    stdin: Option<(u64, ChildStdin)>,
    stop_asked: Option<u64>, // vn-render 가 뜨기 전에 누른 멈춤 — 입력이 이어지면 바로 보냄
}

pub struct Jobs {
    pub q: Mutex<Queue>,
    wake: Condvar,
    file: PathBuf,
    scratch: PathBuf, // 시험·속도 재기 결과 자리
    work: PathBuf,    // 결과 옆에 못 만들 때 쓰는 완성본 작업 폴더(끝나면 지움, 멈추면 남겨 이어함)
    thumbs: PathBuf,  // 끝난 작업의 마지막 그림(작업 폴더를 지워도 줄에 보이게)
    data: PathBuf,    // 앱 자료 폴더(훑은 밝기 scan/·분석 analysis_cache/)
}

/// vn-render 위치: VN_RENDER → 앱 옆 → 개발 중이면 build/rust/release
pub fn renderer_exe() -> PathBuf {
    if let Some(p) = std::env::var_os("VN_RENDER") {
        return p.into();
    }
    let name = if cfg!(windows) { "vn-render.exe" } else { "vn-render" };
    if let Some(p) = std::env::current_exe().ok().and_then(|e| e.parent().map(|d| d.join(name))).filter(|p| p.is_file()) {
        return p;
    }
    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../build/rust/release").join(name)
}

/// 작업 줄 파일 읽기. 없으면 빈 줄. 못 읽으면 그 파일을 jobs.json.bad-<초> 로 비켜 두고 빈 줄로 시작 —
/// 그대로 두면 다음 저장이 덮어써 멈춰 둔 작업(이어하기 조각은 남아 있음)을 되살릴 길이 없어짐
fn read_jobs(file: &Path) -> Vec<Job> {
    let bytes = match std::fs::read(file) {
        Ok(b) => b,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Vec::new(),
        Err(e) => return set_aside(file, &e.to_string()),
    };
    serde_json::from_slice(&bytes).unwrap_or_else(|e| set_aside(file, &e.to_string()))
}

fn set_aside(file: &Path, why: &str) -> Vec<Job> {
    let secs = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    let mut bad = file.as_os_str().to_owned();
    bad.push(format!(".bad-{secs}"));
    let moved = std::fs::rename(file, &bad).map(|_| format!(" → {}", Path::new(&bad).display()));
    say(&format!("작업 줄을 못 읽어 빈 줄로 시작합니다({why}){}", moved.unwrap_or_else(|e| format!(", 비켜 두기 실패: {e}"))));
    Vec::new()
}

impl Jobs {
    /// data = 앱 자료 폴더(jobs.json · tests · work · thumbs)
    pub fn load(data: &Path) -> Arc<Jobs> {
        let file = data.join("jobs.json");
        let mut jobs = read_jobs(&file);
        for j in &mut jobs {
            if j.state == "run" {
                j.state = "paused".into(); // 앱이 꺼질 때 돌던 것 = 멈춘 것(끝난 조각까지 있음)
            }
        }
        // 남아 있는 시험 폴더(tests/jobN)의 번호도 봄: 줄에서 지운 마지막 작업 번호를 다시 쓰면 새 시험이 옛 폴더를
        // 이어받아 다른 원본의 옛 결과가 "완료"로 뜰 수 있음
        let left = std::fs::read_dir(data.join("tests"))
            .into_iter()
            .flatten()
            .flatten()
            .filter_map(|e| e.file_name().to_str()?.strip_prefix("job")?.parse::<u64>().ok());
        let next_id = jobs.iter().map(|j| j.id).chain(left).max().unwrap_or(0) + 1;
        Arc::new(Jobs {
            q: Mutex::new(Queue { jobs, next_id, stdin: None, stop_asked: None }),
            wake: Condvar::new(),
            file,
            scratch: data.join("tests"),
            work: data.join("work"),
            thumbs: data.join("thumbs"),
            data: data.to_path_buf(),
        })
    }

    fn save(&self, q: &Queue) {
        if let Some(d) = self.file.parent() {
            let _ = std::fs::create_dir_all(d);
        }
        // 드라이브가 차서 쓰다 끊겨도 예전 목록이 남게(바꿔 끼움)
        let res = serde_json::to_vec_pretty(&q.jobs).map_err(|e| e.to_string()).and_then(|b| write_bytes(&self.file, &b));
        if let Err(e) = res {
            say(&format!("작업 줄 저장 실패: {e}"));
        }
    }

    pub fn list(&self) -> Vec<Job> {
        lock(&self.q).jobs.clone()
    }

    /// 넣기. 시험·속도 재기는 기다리는 작업들 앞에(돌고 있는 것 바로 뒤)
    pub fn add(&self, mut j: Job) -> u64 {
        let mut q = lock(&self.q);
        j.id = q.next_id;
        q.next_id += 1;
        j.state = "wait".into();
        j.progress = Value::Object(Default::default());
        let id = j.id;
        if j.kind.is_some() {
            j.out = self.scratch.join(format!("job{id}")).display().to_string();
            let at = q.jobs.iter().position(|x| x.state == "wait").unwrap_or(q.jobs.len());
            q.jobs.insert(at, j);
            self.prune_tests(&q);
        } else {
            j.dest = j.dest.as_deref().map(|d| unique_path(Path::new(d)).display().to_string());
            j.out = self.work_dir(j.dest.as_deref(), id).display().to_string();
            q.jobs.push(j);
        }
        self.save(&q);
        self.wake.notify_all();
        id
    }

    /// stop / resume / remove / up / down
    pub fn act(&self, id: u64, act: &str) -> Result<(), String> {
        let mut q = lock(&self.q);
        let i = q.jobs.iter().position(|j| j.id == id).ok_or(vn::lang::tr("작업이 없습니다", "No such job"))?;
        match act {
            "stop" => {
                if q.jobs[i].state == "run" {
                    match q.stdin.as_mut().filter(|(sid, _)| *sid == id) {
                        Some((sid, pipe)) => send_stop(pipe)
                            .map_err(|e| vn::t!("멈춤 보내기 실패({sid}): {e}", "Couldn't send stop ({sid}): {e}"))?,
                        None => q.stop_asked = Some(id),
                    }
                    q.jobs[i].message = vn::lang::tr("멈추는 중…", "Stopping…").into();
                } else if q.jobs[i].state == "wait" {
                    q.jobs[i].state = "paused".into();
                }
            }
            "resume" => {
                if matches!(q.jobs[i].state.as_str(), "paused" | "failed") {
                    q.jobs[i].state = "wait".into();
                    q.jobs[i].message.clear();
                }
            }
            "remove" => {
                if q.jobs[i].state == "run" {
                    return Err(vn::lang::tr("돌고 있는 작업은 먼저 멈춰 주세요", "Stop the running job first").into());
                }
                let j = q.jobs.remove(i);
                if j.kind.is_none() {
                    self.drop_work(Path::new(&j.out)); // 덜 끝난 작업의 조각(이어하기용)도 버림
                }
            }
            "up" if i > 0 => q.jobs.swap(i, i - 1),
            "down" if i + 1 < q.jobs.len() => q.jobs.swap(i, i + 1),
            "up" | "down" => {}
            _ => return Err(vn::t!("모르는 동작: {act}", "Unknown action: {act}")),
        }
        self.save(&q);
        self.wake.notify_all();
        Ok(())
    }

    /// 끌어 놓기 순서 바꾸기: id 를 to 자리로
    pub fn move_to(&self, id: u64, to: usize) -> Result<(), String> {
        let mut q = lock(&self.q);
        let i = q.jobs.iter().position(|j| j.id == id).ok_or(vn::lang::tr("작업이 없습니다", "No such job"))?;
        let j = q.jobs.remove(i);
        let to = to.min(q.jobs.len());
        q.jobs.insert(to, j);
        self.save(&q);
        Ok(())
    }
}

fn send_stop(pipe: &mut ChildStdin) -> std::io::Result<()> {
    pipe.write_all(b"stop\n").and_then(|_| pipe.flush())
}
