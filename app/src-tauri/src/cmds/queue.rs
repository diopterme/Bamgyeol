//! 작업 줄 명령: 넣기(준비 탭에서 고친 하늘·잰 움직임·훑은 밝기를 붙여)·멈춤·순서, 작업 그림 읽기
use std::path::PathBuf;

use serde_json::{json, Value};
use vn::engine;

use super::sky::{save_sky, save_sky_motion, save_steady};
use crate::jobs::Job;
use crate::util::lock;
use crate::{Ctx, Res};

pub fn job_list(st: &Ctx) -> Vec<Job> {
    st.jobs.list()
}

fn emit_jobs(st: &Ctx) {
    st.send("jobs", json!(st.jobs.list()));
}

pub fn job_add(st: &Ctx, mut job: Job) -> Res<u64> {
    engine::Settings::from_json(&job.settings)?; // 잘못된 값이면 넣기 전에
    if let Some((_, file)) = lock(&st.lumas).as_ref().filter(|(src, _)| *src == job.src) {
        job.lumas = Some(file.clone());
    }
    let edit =
        lock(&st.session).as_ref().filter(|s| s.path == job.src).and_then(|s| s.sky_edit().map(|(v, h, w)| (v.to_vec(), h, w)));
    if let Some((v, h, w)) = edit {
        job.sky = Some(save_sky(st, (&v, h, w))?);
    }
    // 미리보기가 쓴 제자리 물체를 완성본도 그대로(분석이 다른 장으로 다시 찾지 않게)
    let steady = lock(&st.session).as_ref().filter(|s| s.path == job.src).and_then(|s| {
        let i = s.src.info();
        s.steady_full().map(|m| (m.to_vec(), i.height, i.width))
    });
    if let Some((m, h, w)) = steady {
        job.steady = Some(save_steady(st, (&m, h, w))?);
    }
    let held = job.settings.get("sky_hold").and_then(Value::as_bool) == Some(true);
    let motion =
        lock(&st.session).as_ref().filter(|s| s.path == job.src && held).and_then(|s| s.sky_motion().map(<[f64]>::to_vec));
    if let Some(v) = motion {
        job.sky_motion = Some(save_sky_motion(st, &v)?);
    }
    let id = st.jobs.add(job);
    emit_jobs(st);
    Ok(id)
}

pub fn job_act(st: &Ctx, id: u64, act: String) -> Res<()> {
    st.jobs.act(id, &act)?;
    emit_jobs(st);
    Ok(())
}

pub fn job_move(st: &Ctx, id: u64, to: usize) -> Res<()> {
    st.jobs.move_to(id, to)?;
    emit_jobs(st);
    Ok(())
}

/// 작업 줄 "최근 완성 장" 그림(JPG)·구간 시험 미리보기 영상(MP4) 바이트.
/// 서버 모드에선 같은 망 누구나 부르므로 앱 자료 폴더·작업 폴더 아래이거나 작업 줄이 알려 준 그림만 읽음
pub fn read_jpg(st: &Ctx, path: String) -> Res<Vec<u8>> {
    if !(path.ends_with(".jpg") || path.ends_with(".mp4")) {
        return Err(vn::lang::tr("JPG·MP4 만 읽습니다", "Only JPG and MP4 files can be read").into());
    }
    let real = std::fs::canonicalize(&path).map_err(|e| format!("{path}: {e}"))?;
    let canon = |p: &str| std::fs::canonicalize(p).ok();
    let jobs = st.jobs.list();
    let mut roots: Vec<PathBuf> = jobs.iter().filter_map(|j| canon(&j.out)).collect();
    roots.extend(std::fs::canonicalize(&st.data).ok());
    let files: Vec<PathBuf> =
        jobs.iter().flat_map(|j| JPG_KEYS.iter().filter_map(|k| j.progress[*k].as_str().and_then(canon))).collect();
    if !jpg_allowed(&real, &roots, &files) {
        return Err(vn::t!(
            "{path}: 앱 자료·작업 폴더 밖 파일은 읽지 않습니다",
            "{path}: files outside the app data and job folders are not read"
        ));
    }
    std::fs::read(&real).map_err(|e| format!("{path}: {e}"))
}

/// 작업 줄 진행 소식 중 화면이 read_jpg 로 읽는 그림·영상 경로 키(끝나면 결과 옆으로 옮겨짐)
const JPG_KEYS: [&str; 5] = ["after", "before", "trails_sdr", "video", "thumb"];

fn jpg_allowed(real: &std::path::Path, roots: &[PathBuf], files: &[PathBuf]) -> bool {
    roots.iter().any(|r| real.starts_with(r)) || files.iter().any(|f| f == real)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn jpg_only_inside_allowed() {
        let roots = [PathBuf::from("/data"), PathBuf::from("/out/.bamgyeol_work/job3")];
        let files = [PathBuf::from("/pics/clip_after.mp4")];
        let ok = |p: &str| jpg_allowed(std::path::Path::new(p), &roots, &files);
        assert!(ok("/data/thumbs/job3.jpg"));
        assert!(ok("/out/.bamgyeol_work/job3/progress.jpg"));
        assert!(ok("/pics/clip_after.mp4"));
        assert!(!ok("/pics/holiday.jpg"));
        assert!(!ok("/database/x.jpg")); // 글자 앞부분만 같은 다른 폴더
    }
}
