//! 작업 하나 → vn-render 명령줄(플래그 이름은 rust/src/main.rs AllArgs), 원본·분석 캐시 열쇠
use std::path::{Path, PathBuf};
use std::process::Command;

use serde_json::Value;

use super::{renderer_exe, Job, Jobs};
use crate::util::hash_with;

/// 원본이 그대로인지 보는 표: 경로 + (영상) 크기·고친 시각 / (사진 폴더) 파일 수 + 첫·끝 파일 크기·고친 시각
fn source_mark(src: &str) -> Option<String> {
    let stat = |p: &Path| -> Option<String> {
        let m = std::fs::metadata(p).ok()?;
        let t = m.modified().ok()?.duration_since(std::time::UNIX_EPOCH).ok()?.as_nanos();
        Some(format!("{}:{t}", m.len()))
    };
    let p = Path::new(src);
    if p.is_file() {
        return Some(format!("{src}|{}", stat(p)?));
    }
    let mut names: Vec<PathBuf> = std::fs::read_dir(p).ok()?.flatten().map(|e| e.path()).filter(|f| f.is_file()).collect();
    names.sort();
    Some(format!("{src}|{}|{}|{}", names.len(), stat(names.first()?)?, stat(names.last()?)?))
}

fn hash_of(v: &str) -> u64 {
    use std::hash::Hash;
    hash_with(|h| v.hash(h))
}

/// 원본 전체를 훑은 작은 밝기 파일 자리(원본이 바뀌면 이름이 달라짐). 앱 "깜빡임 재기"·렌더 분석이 남기고 다음 작업이 --lumas 로 씀
pub fn lumas_file(data: &Path, src: &str) -> Option<PathBuf> {
    Some(data.join("scan").join(format!("lumas_{:016x}.npy", hash_of(&source_mark(src)?))))
}

/// 남긴 밝기 파일 중 keep 말고 다 지움(원본 하나 몫만 둠 — 긴 사진 묶음이면 GB 단위)
pub fn prune_lumas(data: &Path, keep: &Path) {
    for e in std::fs::read_dir(data.join("scan")).into_iter().flatten().flatten() {
        if e.path() != keep {
            let _ = std::fs::remove_file(e.path()); // 렌더가 읽는 중이면(윈도우) 못 지워도 그대로
        }
    }
}

/// 분석 결과(깜빡임 곱·하늘 지도)를 다른 작업과 같이 쓸 열쇠: 렌더 분석이 보는 것 전부(원본·구간·깜빡임 손잡이·별 정렬·
/// 하늘 기준 장·고친 하늘 본·계산 장치·vn-render 판). 깜빡임 한 번 더는 단계가 둘이라 안 나눔
pub(super) fn analysis_key(j: &Job) -> Option<String> {
    let s = &j.settings;
    if s.get("flicker_again").and_then(Value::as_bool) == Some(true) {
        return None;
    }
    let knobs: Vec<String> = [
        "flicker",
        "flicker_local",
        "flicker_window",
        "flicker_cells",
        "real_change",
        "flicker_limit",
        "align",
        "device",
        "sky_frame",
        "sky_hold",
    ]
    .iter()
    .map(|k| format!("{k}={}", s.get(*k).unwrap_or(&Value::Null)))
    .collect();
    let exe = renderer_exe();
    let m = std::fs::metadata(&exe).ok()?;
    let exe_t = m.modified().ok()?.duration_since(std::time::UNIX_EPOCH).ok()?.as_nanos();
    Some(format!(
        "{:016x}",
        hash_of(&format!(
            "{}|{:?}|{:?}|{}|{:?}|{:?}|{:?}|{}:{exe_t}",
            source_mark(&j.src)?,
            j.start,
            j.count,
            knobs.join(","),
            j.sky,
            j.sky_motion,
            j.steady,
            m.len()
        ))
    ))
}

impl Jobs {
    pub(super) fn command(&self, j: &Job) -> Command {
        let mut c = vn::command(renderer_exe());
        c.args(["all", &j.src, &j.out, "--settings", &j.settings.to_string(), "--progress", "json"]);
        if j.kind.as_deref() != Some("test") {
            c.args(["--compare", "0"]); // 비교용 SDR 영상은 구간 시험만 봄(완성 작업은 다 만든 뒤 폴더째 지움)
        }
        let lumas = self.lumas_arg(&mut c, j);
        for (flag, v) in options(j, lumas) {
            c.args([flag, &v]);
        }
        if let Some(t) = j.threads {
            c.env(vn::render::THREADS_ENV, t.to_string());
        }
        c
    }

    /// 훑은 밝기: 작업에 붙은 것, 없으면 같은 원본을 앞서 훑어 남긴 것(앱을 껐다 켜도) → --lumas 값.
    /// 둘 다 없으면 렌더가 전체를 훑을 때 그 자리에 남기게 함(환경 변수)
    fn lumas_arg(&self, c: &mut Command, j: &Job) -> Option<String> {
        let cached = lumas_file(&self.data, &j.src);
        let have = j.lumas.clone().filter(|p| Path::new(p).is_file());
        if let Some(p) = have.or_else(|| cached.clone().filter(|p| p.is_file()).map(|p| p.display().to_string())) {
            return Some(p);
        }
        if let Some(p) = cached {
            if let Some(d) = p.parent() {
                let _ = std::fs::create_dir_all(d);
            }
            prune_lumas(&self.data, &p);
            c.env(vn::render::LUMAS_OUT_ENV, p);
        }
        None
    }
}

/// 작업에 적힌 고르기 → (플래그, 값). 없는 것은 빼서 vn-render 기본을 씀
fn options(j: &Job, lumas: Option<String>) -> Vec<(&'static str, String)> {
    let num = |v: Option<u32>| v.map(|b| b.to_string());
    let count = |v: Option<usize>| v.map(|n| n.to_string());
    let one_place = |v: Option<f64>| v.map(|g| format!("{g:.1}"));
    let list = [
        ("--format", j.format.clone()),
        ("--video", j.video.clone()),
        ("--lumas", lumas),
        ("--sky", j.sky.clone()),
        ("--sky-motion", j.sky_motion.clone()),
        ("--steady", j.steady.clone()),
        ("--noise", j.noise.clone()),
        ("--trails", j.trails.clone()),
        ("--trails-gap", j.trails_gap.map(|g| if g { "1" } else { "0" }.to_string())),
        ("--video-only", j.video_only.then(|| "1".to_string())),
        ("--photo-color", j.photo_color.clone()),
        ("--photo-tone", j.photo_tone.clone()),
        ("--video-color", j.video_color.clone()),
        ("--video-tone", j.video_tone.clone()),
        ("--video-profile", j.video_profile.clone()),
        ("--photo-bits", num(j.photo_bits)),
        ("--video-bits", num(j.video_bits)),
        ("--video-crf", num(j.video_crf)),
        ("--mem-gb", one_place(j.mem_gb)),
        ("--workers", count(j.workers)),
        ("--strip-from", one_place(j.strip_from)),
        ("--start", count(j.start)),
        ("--count", count(j.count)),
    ];
    list.into_iter().filter_map(|(k, v)| v.map(|v| (k, v))).collect()
}
