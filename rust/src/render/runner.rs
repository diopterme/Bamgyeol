//! 조각 프로세스들을 돌림: 띄우기·장 소식 옮기기·멈춤과 공간 지키기·실패한 조각을 띠·CPU 로 다시
use std::collections::BTreeSet;
use std::fs::File;
use std::path::Path;
use std::process::{Child, ChildStdin, ExitStatus, Stdio};
use std::sync::mpsc::{channel, Receiver, Sender};
use std::time::{Duration, Instant};

use serde_json::{json, Value};

use crate::disk;
use crate::engine::{Result, Settings};
use crate::lang::tr;
use crate::media::MediaInfo;
use crate::progress::{self, say};

use super::all::{AllOpts, RunPlan};
use super::child::{failed, out_of_memory, relay, spawn_watched, step_cmd};
use super::plan::{chunk_on_gpu, MemPlan};
use super::{io, STRIP_ROWS};

const DISK_EVERY: Duration = Duration::from_secs(5); // 저장할 드라이브 남은 공간을 이만큼마다 잼
const DISK_GUESS_FROM: usize = 10; // 이만큼 끝낸 뒤부터 남은 장에 들 공간을 어림
const CHUNK_STALL: Duration = Duration::from_secs(30 * 60); // 도는 조각이 이만큼 한 장도 못 끝내면 멈춘 것으로 봄(큰 장 CPU 도 장당 1분 안쪽)
const EVENT_WAIT: Duration = Duration::from_millis(500); // 장 소식을 기다리되 이만큼마다 조각이 끝났나 봄

struct Running {
    left: Vec<(usize, usize)>, // 이 프로세스가 아직 못 끝낸 조각(차례대로)
    log: String,
    child: Child,
    on_gpu: bool,
    _stdin: ChildStdin,
}

/// 끝낸 장 세기(화면 진행·남은 시간·공간 어림)
struct Tally {
    done: usize,
    done0: usize, // 이번에 시작할 때 이미 끝나 있던 장
    t0: Instant,
    counted: BTreeSet<Option<u64>>, // 다시 도는 조각이 같은 장을 두 번 세지 않게
    last_frame: Instant,
    notes_seen: BTreeSet<String>,
    disk_at: Instant,
}

pub(super) struct Runner<'a> {
    path: &'a str,
    info: &'a MediaInfo,
    out: &'a str,
    s: &'a Settings,
    o: &'a AllOpts,
    plan: &'a mut RunPlan,
    running: Vec<Running>,
    strip_retry: BTreeSet<usize>, // 메모리가 모자라 띠로 다시 도는 조각
    cpu_retry: BTreeSet<usize>,   // 띠로도 GPU 메모리가 모자라 CPU 로 다시 도는 조각
    etx: Sender<Value>,
    erx: Receiver<Value>,
    tally: Tally,
}

impl<'a> Runner<'a> {
    pub(super) fn new(
        path: &'a str,
        info: &'a MediaInfo,
        out: &'a str,
        s: &'a Settings,
        o: &'a AllOpts,
        plan: &'a mut RunPlan,
    ) -> Self {
        let (etx, erx) = channel::<Value>();
        let done = plan.total - plan.todo.iter().map(|(a, b)| b - a).sum::<usize>();
        let now = Instant::now();
        let tally = Tally {
            done,
            done0: done,
            t0: now,
            counted: BTreeSet::new(),
            last_frame: now,
            notes_seen: BTreeSet::new(),
            disk_at: now,
        };
        Runner {
            path,
            info,
            out,
            s,
            o,
            plan,
            running: Vec::new(),
            strip_retry: BTreeSet::new(),
            cpu_retry: BTreeSet::new(),
            etx,
            erx,
            tally,
        }
    }

    /// 남은 조각을 다 돌림(실패하면 띠·CPU 로 한 번씩 다시, 그래도 안 되면 오류)
    pub(super) fn run(mut self) -> Result<()> {
        while !self.plan.todo.is_empty() || !self.running.is_empty() {
            self.spawn_ready()?;
            let mut evs: Vec<Value> = self.erx.recv_timeout(EVENT_WAIT).into_iter().collect();
            evs.extend(self.erx.try_iter());
            self.relay_events(evs);
            self.check_stall()?;
            self.check_disk()?;
            self.reap()?;
        }
        Ok(())
    }

    /// 동시 조각 수까지 띄움. 한 번에 하나만 돌면 프로세스 하나가 같은 계획의 조각을 이어서(엔진·GPU·원본 열기·저장 도구를
    /// 조각마다 새로 안 띄움). 조각마다 처리기는 새로 만들어 결과는 따로 돌린 것과 같음
    fn spawn_ready(&mut self) -> Result<()> {
        while !self.plan.todo.is_empty() && self.running.len() < self.plan.pm.workers {
            let (a, b) = self.plan.todo.remove(0);
            let (strip, cpu) = (&self.strip_retry, &self.cpu_retry);
            let same = |x: usize| strip.contains(&x) == strip.contains(&a) && cpu.contains(&x) == cpu.contains(&a);
            let mut batch = vec![(a, b)];
            while self.plan.pm.workers == 1 && self.plan.todo.first().is_some_and(|&(x, _)| same(x)) {
                batch.push(self.plan.todo.remove(0));
            }
            let on_gpu = !self.cpu_retry.contains(&a) && chunk_on_gpu(self.s, self.running.iter().any(|r| r.on_gpu));
            let r = self.spawn_chunk(batch, on_gpu)?;
            self.running.push(r);
        }
        Ok(())
    }

    fn spawn_chunk(&self, batch: Vec<(usize, usize)>, on_gpu: bool) -> Result<Running> {
        let (a, out) = (batch[0].0, self.out);
        let logp = format!("{out}/chunks/{a:05}.log");
        let log = io(File::create(&logp), tr("조각 기록 파일", "Chunk log file"))?;
        let p: &MemPlan = if self.strip_retry.contains(&a) { &self.plan.strip_pm } else { &self.plan.pm };
        let mut c = step_cmd("chunk", self.path, self.info, out, on_gpu)?;
        c.args(batch.iter().flat_map(|(x, y)| [x.to_string(), y.to_string()]));
        c.args([
            "--compare",
            &format!("{}{}", self.o.compare.0 as u8, self.o.compare.1 as u8),
            "--threads",
            &self.plan.threads,
            "--strip-rows",
            &if p.strips { STRIP_ROWS } else { 0 }.to_string(),
        ]);
        for (flag, on) in
            [("--compact", p.compact), ("--strip-hold", p.hold), ("--gpu-lean", p.lean), ("--progress-lines", progress::json())]
        {
            if on {
                c.arg(flag);
            }
        }
        c.stdout(Stdio::piped()).stderr(Stdio::from(io(log.try_clone(), tr("조각 기록 파일", "Chunk log file"))?));
        if self.plan.give_back && std::env::var_os("MallocLargeCache").is_none() {
            c.env("MallocLargeCache", "0");
        }
        let (mut child, keep) = spawn_watched(c)?;
        let (cout, tx) =
            (child.stdout.take().ok_or(tr("조각 출력 연결 실패", "Could not connect chunk output"))?, self.etx.clone());
        std::thread::spawn(move || relay(cout, log, tx));
        say("", json!({"ev": "chunk", "chunk": a, "state": "start", "device": if on_gpu { "gpu" } else { "cpu" }}));
        Ok(Running { left: batch, log: logp, child, on_gpu, _stdin: keep })
    }

    fn chunks_left(&self) -> usize {
        self.running.iter().map(|r| r.left.len()).sum::<usize>() + self.plan.todo.len()
    }

    /// 조각이 보낸 소식을 화면으로: 알림(같은 글은 한 번), 이어 도는 조각의 끝·시작, 장마다 진행
    fn relay_events(&mut self, evs: Vec<Value>) {
        for ev in evs.iter().filter(|e| e["ev"] == "note") {
            if self.tally.notes_seen.insert(ev["text"].to_string()) {
                say("", ev.clone());
            }
        }
        for ev in evs.iter().filter(|e| e["ev"] == "chunk_end") {
            let a = ev["chunk"].as_u64().unwrap_or(u64::MAX) as usize;
            let Some(r) = self.running.iter_mut().find(|r| r.left.first().is_some_and(|c| c.0 == a)) else { continue };
            r.left.remove(0);
            let (next, gpu) = (r.left.first().map(|c| c.0), r.on_gpu);
            let left = self.chunks_left();
            say(
                &crate::t!("조각 {a} 끝 (남은 {left})", "Chunk {a} done ({left} left)"),
                json!({"ev": "chunk", "chunk": a, "state": "done", "chunks_left": left}),
            );
            if let Some(n) = next {
                say("", json!({"ev": "chunk", "chunk": n, "state": "start", "device": if gpu { "gpu" } else { "cpu" }}));
            }
        }
        for ev in evs.into_iter().filter(|e| e["ev"] == "frame") {
            self.count_frame(ev);
        }
    }

    fn count_frame(&mut self, mut ev: Value) {
        let (t, total) = (&mut self.tally, self.plan.total);
        t.last_frame = Instant::now();
        if !t.counted.insert(ev["frame"].as_u64()) {
            return;
        }
        t.done += 1;
        let spf = t.t0.elapsed().as_secs_f64() / (t.done - t.done0) as f64; // 동시 조각까지 친 벽시계 장당
        ev["done"] = t.done.into();
        ev["total"] = total.into();
        ev["sec_per_frame"] = spf.into();
        ev["eta_sec"] = ((total - t.done.min(total)) as f64 * spf).into();
        ev["chunks"] = self.plan.chunks.into();
        say("", ev);
    }

    /// 장 소식은 기계용 출력일 때만 옴(앱·원격): 오래 한 장도 못 끝내면 멈춘 것으로 보고 끔
    fn check_stall(&mut self) -> Result<()> {
        if !(progress::json() && !self.running.is_empty() && self.tally.last_frame.elapsed() > CHUNK_STALL) {
            return Ok(());
        }
        for r in &mut self.running {
            let _ = r.child.kill();
        }
        Err(crate::t!(
            "{}분 동안 한 장도 못 끝내 멈춘 것으로 보고 그만뒀습니다: {}/chunks 기록 확인",
            "No frame finished in {} min, so it was treated as stuck and stopped: check the logs in {}/chunks",
            CHUNK_STALL.as_secs() / 60,
            self.out
        ))
    }

    /// 드라이브가 모자라면 멈춤(도는 조각은 입력이 닫혀 스스로 멈춤). 줄어든 만큼 × 남은 장으로 모자랄 것 같으면 화면이 미리 알림
    fn check_disk(&mut self) -> Result<()> {
        let t = &mut self.tally;
        if t.disk_at.elapsed() < DISK_EVERY {
            return Ok(());
        }
        t.disk_at = Instant::now();
        let Some(f) = disk::free_gb(self.out) else { return Ok(()) };
        let reserve = self.plan.reserve;
        if f < reserve {
            return Err(disk::full_msg(self.out, Some(reserve)));
        }
        if let Some(f0) = self.plan.free0.filter(|_| t.done - t.done0 >= DISK_GUESS_FROM) {
            let need =
                (f0 - f).max(0.0) / (t.done - t.done0) as f64 * (self.plan.total - t.done.min(self.plan.total)) as f64 + reserve;
            say("", json!({"ev": "disk", "disk_free_gb": f, "disk_need_gb": need}));
        }
        Ok(())
    }

    /// 끝난 조각 프로세스를 거둠
    fn reap(&mut self) -> Result<()> {
        let mut i = 0;
        while i < self.running.len() {
            match io(self.running[i].child.try_wait(), tr("조각 확인", "Checking chunk"))? {
                Some(st) => {
                    let r = self.running.remove(i);
                    self.finished(r, st)?;
                }
                None => i += 1,
            }
        }
        Ok(())
    }

    fn finished(&mut self, r: Running, st: ExitStatus) -> Result<()> {
        let Running { mut left, log, on_gpu, .. } = r;
        let out = self.out;
        // 끝 소식을 못 읽은 채 끝났어도 기록 파일이 있으면 끝난 조각
        left.retain(|(a, _)| !Path::new(&format!("{out}/chunks/{a:05}.done")).is_file());
        if !st.success() && !left.is_empty() {
            let (a, b) = left.remove(0);
            for c in left.into_iter().rev() {
                self.plan.todo.insert(0, c); // 못 간 뒤 조각은 다시 줄 앞에(계획 그대로)
            }
            return self.retry_or_fail(a, b, &log, st, on_gpu);
        }
        if !st.success() {
            return Err(failed(tr("조각 실패", "Chunk failed"), &log, &st));
        }
        for (a, _) in left {
            say(
                &crate::t!("조각 {a} 끝 (남은 {})", "Chunk {a} done ({} left)", self.plan.todo.len()),
                json!({"ev": "chunk", "chunk": a, "state": "done", "chunks_left": self.chunks_left()}),
            );
        }
        Ok(())
    }

    /// 실패한 조각 [a, b): 메모리가 모자랐으면 띠로, 띠로도 GPU 메모리가 모자랐으면 CPU 로 다시 줄 앞에. 아니면 오류
    fn retry_or_fail(&mut self, a: usize, b: usize, log: &str, st: ExitStatus, on_gpu: bool) -> Result<()> {
        let all = std::fs::read(log).map(|t| String::from_utf8_lossy(&t).into_owned()).unwrap_or_default();
        // 마지막 "오류:" 부터만 봄: 앞서 다시 풀기로 넘긴 djxl 실패 글을 메모리 부족으로 잘못 보지 않게
        let text = all.rfind("오류:").map_or(all.as_str(), |i| &all[i..]);
        let oom = out_of_memory(text, &st);
        if oom.any && !self.plan.pm.strips && self.strip_retry.insert(a) {
            say(
                &crate::t!("조각 {a}: 메모리가 모자라 띠 처리로 다시", "Chunk {a}: out of memory, retrying in strips"),
                json!({"ev": "note", "text": tr("메모리가 모자라 이 부분은 나눠 계산으로 다시 돌립니다", "Out of memory, so this part is being redone in strips")}),
            );
            self.plan.todo.insert(0, (a, b));
            return Ok(());
        }
        if oom.gpu && on_gpu && self.cpu_retry.insert(a) {
            self.strip_retry.insert(a);
            say(
                &crate::t!(
                    "조각 {a}: 띠로도 GPU 메모리가 모자라 CPU 로 다시",
                    "Chunk {a}: out of GPU memory even in strips, retrying on CPU"
                ),
                json!({"ev": "note", "text": tr("그래픽 카드 메모리가 모자라 이 부분은 CPU 로 다시 돌립니다(느림)", "Out of graphics card memory, so this part is being redone on the CPU (slow)")}),
            );
            self.plan.todo.insert(0, (a, b));
            return Ok(());
        }
        let reserve = self.plan.reserve;
        if disk::is_full_text(text) || disk::free_gb(self.out).is_some_and(|f| f < reserve) {
            return Err(disk::full_msg(self.out, Some(reserve)));
        }
        Err(failed(&crate::t!("조각 {a} 실패", "Chunk {a} failed"), log, &st))
    }
}
