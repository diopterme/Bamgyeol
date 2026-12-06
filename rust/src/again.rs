//! 깜빡임 한 번 더 잡기(설정 flicker_again, 기본 끔).
//! 조각마다 따로 돌아 렌더 안에서는 결과 전체를 못 봄 → 두 단계:
//!   1단계 = 보통 완성본을 중간 결과로(영상 ProRes 10비트, 사진 16비트 TIFF 디더 없음, 원본 밝기·색 그대로)
//!   2단계 = 중간 결과에서 깜빡임을 다시 재고 깜빡임만 고쳐(맞추기·겹치기·다듬기 없음) 고른 형식으로 저장 = <out>/again/
//! 사진 중간 결과는 1단계가 저장하면서 장마다 작은 밝기를 <out>/lumas/ 에 둠 → 2단계가 중간 결과를 다시 훑지 않음.
//! 사진은 바로바로 고침: 2단계 기준을 영상 전체 대신 묶음 앞 STREAM_PAST장 + 뒤 STREAM_AHEAD장으로 재서
//! 1단계가 도는 동안 끝난 묶음부터 2단계를 돌리고 다 쓴 중간 TIFF 를 지움 → 끝까지 기다리지 않고 중간 파일 창고도 없음.
//! 근거·측정은 docs/performance.md(깜빡임 한 번 더).
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;

use serde_json::{json, Value};

use crate::engine::{self, Result, Settings};
use crate::lang::tr;
use crate::npy;
use crate::photo::{self, Target};
use crate::progress::{self, say};
use crate::render::{self, AllOpts, AnalyzeFiles};
use crate::source::Source;

/// 2단계로 넘기는 사용자 설정(깜빡임 손잡이 + 저장·장치)
const KEEP_KEYS: [&str; 14] = [
    "flicker",
    "flicker_local",
    "flicker_window",
    "real_change",
    "flicker_cells",
    "flicker_limit",
    "deband",
    "device",
    "jxl_effort",
    "jxl_distance",
    "jpg_quality",
    "heic_quality",
    "avif_crf",
    "avif_speed",
];
/// 2단계 부분 깜빡임 가로 칸 수 상한 = 화면 전체 깜빡임 칸(lab/flicker.py GRID 6×10).
/// 부분 깜빡임 추정은 흐르는 구름 같은 움직임을 칸 밝기 깜빡임으로 잘못 고치는데, 1단계는 그 뒤 겹치기가 평균해 지우지만
/// 2단계는 그대로 결과에 남아 구름이 멈췄다 튐. 잔 칸 깜빡임은 1단계가 맡고 겹친 뒤 남는 건 넓은 성분이라 굵은 칸으로 충분
const PASS2_CELLS_MAX: u64 = 10;
/// 작업 기록에서 저장 고르기 칸(1단계는 중간 형식이라 뺌)
const SAVE_CFG: [&str; 10] = [
    "format",
    "photo_color",
    "photo_tone",
    "photo_bits",
    "video",
    "video_bits",
    "video_color",
    "video_tone",
    "video_profile",
    "video_crf",
];
/// 바로바로 고치기: 묶음(조각 하나 = render::CHUNK 장) 깜빡임을 재는 앞뒤 장 수. 뒤는 깜빡임 창 ±7 + 닮은 장 찾기 ±12
const STREAM_PAST: usize = 60;
const STREAM_AHEAD: usize = 13;
/// 1단계와 같이 도는 2단계 묶음: 메모리 한도(전체의 몫, 1단계 몫을 빼앗지 않게)·다음 묶음을 기다리는 틈
const STREAM_MEM_FRACTION: f64 = 0.25;
const STREAM_POLL: Duration = Duration::from_secs(2);
/// 중간 사진 폴더의 장 목록(2단계 원본이 1단계가 다 만들기 전에도 장 번호를 알게 — photo::PhotoSource::open_known 이 읽음)
pub const PLANNED: &str = ".vn_planned";

/// 2단계 원본(중간 결과)에 원본의 사진 형식·최대 밝기를 덮음 — 중간 결과가 아니라 원본 따라 저장되게
pub fn apply_source(src: &mut Source, cfg: &Value) {
    let o = &cfg["source"];
    if o.is_null() {
        return;
    }
    let info = src.info_mut();
    if let Some(f) = o["format"].as_str() {
        info.format = f.into();
    }
    info.peak = o["peak"].as_u64().map(|v| v as u32);
}

pub fn run(path: &str, src: &Source, out: &str, settings: &Value, cfg: &Value, o: &AllOpts, video_ext: &str) -> Result<Value> {
    let (set1, photo1) = save_pass1(out, settings, cfg, o)?;
    let (cfg2, out2, o2) = save_pass2(src, out, settings, cfg, o)?;
    say(
        tr("1/2단계: 디노이즈해서 중간 결과로 저장", "Step 1/2: denoising and saving an intermediate result"),
        json!({"ev": "pass", "pass": 1, "passes": 2}),
    );
    // 비교 영상: 원본은 1단계, 결과는 2단계 것만 씀 → 1단계 결과·2단계 원본 비교 영상은 안 만듦
    let o1 = AllOpts { trails: None, photo: photo1, video: (None, None), compare: (o.compare.0, false), ..o.clone() };
    let s1 = Settings::from_json(&set1)?;
    let (d1, stream) = match o.photo {
        Some(_) => {
            let st = Stream::new(src, out, &out2, o.start, &cfg2["settings"], &o2)?;
            let (d1, follow) =
                alongside(|pass1_done| st.follow(pass1_done, video_ext), || render::run_all(path, src, out, &s1, &o1, ".mov"));
            let stopped = match follow {
                Ok(Err(e)) => Some(e),
                Err(_) => Some(tr("예기치 못한 오류", "Unexpected error").to_string()),
                Ok(Ok(())) => None,
            };
            if let Some(e) = stopped {
                say(
                    &crate::t!(
                        "바로바로 고치기 멈춤(남은 장은 1단계 뒤에): {e}",
                        "Stopped fixing as it goes (remaining frames after step 1): {e}"
                    ),
                    json!({"ev": "note", "text": tr("바로바로 고치기를 멈추고 남은 장을 1단계 뒤에 고칩니다", "Stopped fixing as it goes. The remaining frames are fixed after step 1.")}),
                );
            }
            (d1?, Some(st))
        }
        None => (render::run_all(path, src, out, &s1, &o1, ".mov")?, None),
    };

    // 2단계(사진: 아직 안 한 묶음만)
    say(tr("2/2단계: 깜빡임 한 번 더 잡는 중…", "Step 2/2: second flicker pass…"), json!({"ev": "pass", "pass": 2, "passes": 2}));
    let path2 = d1["output"].as_str().ok_or(tr("1단계 결과가 없습니다", "No step 1 result"))?.to_string();
    let mut src2 = Source::open(&path2)?;
    apply_source(&mut src2, &cfg2);
    if let Some(st) = &stream {
        st.gains_left()?;
    }
    let mut d2 = render::run_all(&path2, &src2, &out2, &Settings::from_json(&cfg2["settings"])?, &o2, video_ext)?;
    if let Some(st) = &stream {
        st.clean_all();
    }
    d2["before"] = d1["before"].clone(); // 비교용 원본 = 처음 원본
    Ok(d2)
}

/// 1단계 작업 기록(중간 결과 = 깜빡임 한 번 더 끔, 사진은 디더 없는 16비트 TIFF) → (1단계 설정, 사진 저장 고르기)
fn save_pass1(out: &str, settings: &Value, cfg: &Value, o: &AllOpts) -> Result<(Value, Option<Target>)> {
    let mut set1 = settings.clone();
    set1["flicker_again"] = false.into();
    let photo1 = o.photo.as_ref().map(|_| {
        set1["deband"] = false.into(); // 중간 결과는 디더 없이(2단계가 저장할 때 한 번만)
        Target { format: Some("tiff".into()), primaries: None, transfer: None, bits: Some(16) }
    });
    let mut cfg1 = cfg.clone();
    if let Some(m) = cfg1.as_object_mut() {
        for k in SAVE_CFG {
            m.remove(k);
        }
    }
    cfg1["settings"] = set1.clone();
    cfg1["pass"] = 1.into();
    if photo1.is_some() {
        cfg1["format"] = "tiff".into();
        cfg1["photo_bits"] = 16.into();
    }
    render::save_cfg(out, &cfg1)?;
    if photo1.is_some() {
        std::fs::create_dir_all(format!("{out}/lumas")).map_err(|e| crate::t!("밝기 폴더: {e}", "Brightness folder: {e}"))?;
    }
    Ok((set1, photo1))
}

/// 2단계 작업 기록(깜빡임만 고침 + 사용자가 고른 저장) → (작업 기록, 작업 폴더, 선택). 바로바로 고치기가 1단계 도중에 씀
fn save_pass2(src: &Source, out: &str, settings: &Value, cfg: &Value, o: &AllOpts) -> Result<(Value, String, AllOpts)> {
    let mut set2 = json!({"align": "none", "stack": "none", "window": 1, "chroma_window": 0, "spatial": "none"});
    for k in KEEP_KEYS {
        if let Some(v) = settings.get(k) {
            set2[k] = v.clone();
        }
    }
    let cells = settings.get("flicker_cells").and_then(Value::as_u64).unwrap_or(PASS2_CELLS_MAX);
    set2["flicker_cells"] = cells.min(PASS2_CELLS_MAX).into();
    let info = src.info();
    let count = o.count;
    let mut cfg2 = json!({"settings": set2, "start": 0, "count": count, "sky_frame": 0,
                          "source": {"format": info.format, "peak": info.peak}});
    for k in SAVE_CFG {
        if let Some(v) = cfg.get(k).filter(|v| !v.is_null()) {
            cfg2[k] = v.clone();
        }
    }
    let out2 = format!("{out}/again");
    render::save_cfg(&out2, &cfg2)?;
    // 훑은 밝기를 남길 자리는 2단계도 앱이 준 그대로
    let analyze = AnalyzeFiles { lumas_out: o.analyze.lumas_out.clone(), ..Default::default() };
    let o2 = AllOpts { start: 0, count, sky_frame: Some(0), analyze, compare: (false, o.compare.1), ..o.clone() };
    Ok((cfg2, out2, o2))
}

/// main 을 돌리는 동안 follow 를 옆 스레드에서. main 이 끝나면 — panic 이어도 — follow 가 보는 표시가 참이 됨
/// (안 그러면 기다리는 follow 가 영원히 돌아 프로세스가 안 끝남)
fn alongside<T, R: Send>(follow: impl FnOnce(&AtomicBool) -> R + Send, main: impl FnOnce() -> T) -> (T, std::thread::Result<R>) {
    struct SetOnDrop<'a>(&'a AtomicBool);
    impl Drop for SetOnDrop<'_> {
        fn drop(&mut self) {
            self.0.store(true, Ordering::Relaxed);
        }
    }
    let done = AtomicBool::new(false);
    std::thread::scope(|sc| {
        let h = sc.spawn(|| follow(&done));
        let t = {
            let _done = SetOnDrop(&done);
            main()
        };
        (t, h.join())
    })
}

/// 바로바로 고치기(사진): 1단계 중간 TIFF 폴더를 장 목록으로 미리 알고, 묶음마다 앞뒤 밝기로 2단계 깜빡임을 재 돌림
struct Stream {
    out: String,
    out2: String,
    path2: String,
    files: Vec<PathBuf>,
    lumas_at: usize, // 1단계 밝기 파일 번호 = lumas_at + 2단계 장 번호
    count: usize,
    set2: Value,
    o2: AllOpts,
}

impl Stream {
    /// o2 = 2단계 선택(장 수 = o2.count), start = 1단계 첫 장(원본 차례)
    fn new(src: &Source, out: &str, out2: &str, start: usize, set2: &Value, o2: &AllOpts) -> Result<Self> {
        let count = o2.count;
        let stems = src.stems();
        let path2 = format!("{out}/frames");
        std::fs::create_dir_all(&path2).map_err(|e| crate::t!("사진 폴더: {e}", "Photo folder: {e}"))?;
        let ext = photo::out_ext("tiff");
        let files: Vec<PathBuf> = stems
            .get(start..start + count)
            .ok_or(tr("장 번호가 원본 밖입니다", "Frame number is outside the source"))?
            .iter()
            .map(|s| Path::new(&path2).join(format!("{s}{ext}")))
            .collect();
        let list: Vec<String> = files.iter().map(|f| f.file_name().unwrap_or_default().to_string_lossy().into_owned()).collect();
        std::fs::write(format!("{path2}/{PLANNED}"), list.join("\n"))
            .map_err(|e| crate::t!("장 목록 쓰기: {e}", "Writing frame list: {e}"))?;
        Ok(Stream {
            out: out.into(),
            out2: out2.into(),
            path2,
            files,
            lumas_at: start,
            count,
            set2: set2.clone(),
            o2: o2.clone(),
        })
    }

    fn edges(&self) -> Vec<(usize, usize)> {
        (0..self.count).step_by(render::CHUNK).map(|a| (a, (a + render::CHUNK).min(self.count))).collect()
    }

    fn window(&self, a: usize, b: usize) -> (usize, usize) {
        (a.saturating_sub(STREAM_PAST), (b + STREAM_AHEAD).min(self.count))
    }

    fn luma_path(&self, k: usize) -> String {
        format!("{}/lumas/{:06}.npy", self.out, self.lumas_at + k)
    }

    fn done(&self, a: usize) -> bool {
        Path::new(&format!("{}/chunks/{a:05}.done", self.out2)).is_file()
    }

    /// 묶음 [a, b) 를 돌릴 수 있나: 앞뒤 밝기가 다 있고 묶음 사진이 다 저장됨(밝기는 사진 이름 바꾸기 전에 씀)
    fn ready(&self, a: usize, b: usize) -> bool {
        let (lo, hi) = self.window(a, b);
        (lo..hi).all(|k| Path::new(&self.luma_path(k)).is_file()) && self.files[a..b].iter().all(|f| f.is_file())
    }

    /// 2단계 분석 파일(장 수만큼) 중 이 묶음들 줄을 주변 장으로 잰 값으로. 아직 안 잰 줄은 1(안 고침)
    fn write_gains(&self, parts: &[(usize, usize)]) -> Result<()> {
        if parts.is_empty() {
            return Ok(());
        }
        let s2 = Settings::from_json(&self.set2)?;
        let dir = render::analysis_dir(&self.out2);
        std::fs::create_dir_all(&dir).map_err(|e| crate::t!("분석 폴더: {e}", "Analysis folder: {e}"))?;
        let (gp, cp) = (format!("{dir}/g.npy"), format!("{dir}/cells.npy"));
        let mut old = npy::read::<f64>(&gp).ok().zip(npy::read::<f64>(&cp).ok()).filter(|((gs, _), _)| gs[..] == [self.count]);
        let mut g = old.as_mut().map_or(vec![1.0; self.count], |((_, g), _)| std::mem::take(g));
        let mut cells: Option<(Vec<usize>, Vec<f64>)> = old.map(|(_, c)| c);
        for &(a, b) in parts {
            let (lo, hi) = self.window(a, b);
            let mut lumas = Vec::new();
            let mut dims = None;
            for k in lo..hi {
                let (shape, v) = npy::read::<f32>(&self.luma_path(k))?;
                if *dims.get_or_insert(shape.clone()) != shape {
                    return Err(tr("1단계 밝기 크기가 장마다 다릅니다", "Step 1 brightness size differs between frames").into());
                }
                lumas.extend(v);
            }
            let d = dims.ok_or(tr("1단계 밝기가 없습니다", "No step 1 brightness"))?;
            let (gw, cw) = engine::flicker_analysis(&lumas, hi - lo, d[0], d[1], &s2)?;
            let (gy, gx) = engine::flicker_grid(d[0], d[1], &s2)?;
            let n = gy * gx;
            let c = cells.get_or_insert_with(|| (vec![self.count, gy, gx], vec![1.0; self.count * n]));
            if c.0 != [self.count, gy, gx] {
                *c = (vec![self.count, gy, gx], vec![1.0; self.count * n]);
            }
            g[a..b].copy_from_slice(&gw[a - lo..b - lo]);
            c.1[a * n..b * n].copy_from_slice(&cw[(a - lo) * n..(b - lo) * n]);
        }
        let (cshape, cv) = cells.ok_or(tr("깜빡임 칸이 없습니다", "No flicker cells"))?;
        npy::write(&gp, &[self.count], &g)?;
        npy::write(&cp, &cshape, &cv)?;
        let meta = json!({"frames": self.count, "moves": false});
        std::fs::write(format!("{dir}/meta.json"), meta.to_string())
            .map_err(|e| crate::t!("분석 기록: {e}", "Analysis record: {e}"))
    }

    /// 2단계가 끝낸 묶음의 중간 사진 지우기(다 쓴 것)
    fn clean(&self, a: usize, b: usize) {
        for f in &self.files[a..b] {
            let _ = std::fs::remove_file(f);
        }
    }

    fn clean_all(&self) {
        self.clean(0, self.count);
        let _ = std::fs::remove_file(format!("{}/{PLANNED}", self.path2));
    }

    /// 1단계가 도는 동안: 준비된 묶음부터 차례로 2단계(화면 진행 줄엔 안 냄). 1단계가 끝나면 지금 묶음까지만
    fn follow(&self, pass1_done: &AtomicBool, video_ext: &str) -> Result<()> {
        progress::quiet_here(true);
        let mut src2 = None;
        let s2 = Settings::from_json(&self.set2)?;
        let cfg2: Value = serde_json::from_slice(
            &std::fs::read(format!("{}/settings.json", self.out2))
                .map_err(|e| crate::t!("2단계 기록: {e}", "Step 2 record: {e}"))?,
        )
        .map_err(|e| crate::t!("2단계 기록 형식: {e}", "Step 2 record format: {e}"))?;
        let mem = engine::total_memory_gb() * STREAM_MEM_FRACTION;
        for (a, b) in self.edges() {
            if self.done(a) {
                self.clean(a, b);
                continue;
            }
            if b == self.count {
                return Ok(()); // 끝 묶음은 1단계 뒤(2단계 원본을 열 사진이 하나는 남게)
            }
            while !self.ready(a, b) {
                if pass1_done.load(Ordering::Relaxed) {
                    return Ok(());
                }
                std::thread::sleep(STREAM_POLL);
            }
            if pass1_done.load(Ordering::Relaxed) {
                return Ok(()); // 남은 건 1단계 뒤 2단계가 진행 줄과 함께
            }
            if src2.is_none() {
                let mut s = Source::open(&self.path2)?;
                apply_source(&mut s, &cfg2);
                src2 = Some(s);
            }
            self.write_gains(&[(a, b)])?;
            let o = AllOpts { start: a, count: b - a, workers: Some(1), mem_gb: Some(mem), ..self.o2.clone() };
            render::run_all(&self.path2, src2.as_ref().unwrap(), &self.out2, &s2, &o, video_ext)?;
            self.clean(a, b);
        }
        Ok(())
    }

    /// 1단계 뒤: 아직 안 한 묶음의 깜빡임(이제 밝기가 다 있음)
    fn gains_left(&self) -> Result<()> {
        let left: Vec<(usize, usize)> = self.edges().into_iter().filter(|&(a, _)| !self.done(a)).collect();
        self.write_gains(&left)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// 1단계가 panic 해도 따라가기 스레드가 멈춰 panic 이 그대로 올라옴(안 그러면 따라가기가 영원히 기다려 프로세스가 안 끝남)
    #[test]
    fn follower_stops_when_main_panics() {
        let (tx, rx) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            let r = std::panic::catch_unwind(|| {
                alongside(
                    |done: &AtomicBool| {
                        while !done.load(Ordering::Relaxed) {
                            std::thread::sleep(Duration::from_millis(5));
                        }
                    },
                    || -> () { panic!("1단계 실패") },
                )
            });
            let _ = tx.send(r.is_err());
        });
        assert_eq!(rx.recv_timeout(Duration::from_secs(10)), Ok(true));
    }
}
