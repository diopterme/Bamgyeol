//! 끝난 완성본 옮기기·작업 폴더 정리
use std::path::{Path, PathBuf};

use serde_json::Value;

use super::{Job, Jobs, Queue};
use crate::util::lock;

const KEEP_TESTS: usize = 6; // 시험 결과 폴더는 최근 이만큼만 남김
                             // 완성본 조각은 결과와 같은 디스크에서(8K 긴 영상도 시스템 디스크를 안 채우고, 끝날 때 옮기기 = 이름만 바꾸기)
const WORK_DIR: &str = ".bamgyeol_work";

/// 윈도우는 점으로 시작해도 안 숨으니 숨김 속성
fn hide(dir: &Path) {
    if cfg!(windows) {
        let _ = vn::command("attrib").arg("+h").arg(dir).status();
    }
}

/// 이미 있으면 이름 뒤에 _2, _3 …(확장자 앞)
pub(super) fn unique_path(p: &Path) -> PathBuf {
    if !p.exists() {
        return p.to_path_buf();
    }
    let stem = p.file_stem().unwrap_or_default().to_string_lossy().into_owned();
    let ext = p.extension().map(|e| format!(".{}", e.to_string_lossy())).unwrap_or_default();
    (2..).map(|i| p.with_file_name(format!("{stem}_{i}{ext}"))).find(|q| !q.exists()).unwrap()
}

/// 옮기기: 같은 디스크면 이름만 바꾸고, 아니면 복사 후 지움(폴더도)
fn move_path(from: &Path, to: &Path) -> std::io::Result<()> {
    if let Some(d) = to.parent() {
        std::fs::create_dir_all(d)?;
    }
    if std::fs::rename(from, to).is_ok() {
        return Ok(());
    }
    if from.is_dir() {
        std::fs::create_dir_all(to)?;
        for e in std::fs::read_dir(from)? {
            let e = e?;
            move_path(&e.path(), &to.join(e.file_name()))?;
        }
        std::fs::remove_dir(from)
    } else {
        std::fs::copy(from, to)?;
        std::fs::remove_file(from)
    }
}

impl Jobs {
    /// 완성본 작업 폴더: 결과 옆 숨김 폴더, 거기에 못 만들면 앱 자료 work
    pub(super) fn work_dir(&self, dest: Option<&str>, id: u64) -> PathBuf {
        let near = dest.and_then(|d| Path::new(d).parent()).map(|p| p.join(WORK_DIR));
        if let Some(w) = near.filter(|w| std::fs::create_dir_all(w).is_ok()) {
            hide(&w);
            return w.join(format!("job{id}"));
        }
        self.work.join(format!("job{id}"))
    }

    /// 앱이 만든 완성본 작업 폴더인지(지우기 전 확인)
    fn is_work(&self, out: &Path) -> bool {
        out.parent().is_some_and(|p| p == self.work || p.file_name().is_some_and(|n| n == WORK_DIR))
    }

    /// 작업 폴더를 지우고, 결과 옆 숨김 폴더가 비면 그것도
    pub(super) fn drop_work(&self, out: &Path) {
        if !self.is_work(out) {
            return;
        }
        let _ = std::fs::remove_dir_all(out);
        if let Some(p) = out.parent().filter(|p| *p != self.work) {
            let _ = std::fs::remove_dir(p); // 다른 작업이 쓰는 중이면 안 비어 그대로
        }
    }

    /// 줄에서 빠진 오래된 시험 결과 폴더 지움(최근 KEEP_TESTS 개만)
    pub(super) fn prune_tests(&self, q: &Queue) {
        let Ok(rd) = std::fs::read_dir(&self.scratch) else { return };
        let live: Vec<String> = q.jobs.iter().map(|j| j.out.clone()).collect();
        let mut dirs: Vec<(u64, PathBuf)> = rd
            .flatten()
            .filter_map(|e| e.file_name().to_str()?.strip_prefix("job")?.parse().ok().map(|n| (n, e.path())))
            .filter(|(_, p)| !live.contains(&p.display().to_string()))
            .collect();
        dirs.sort();
        for (_, p) in dirs.iter().rev().skip(KEEP_TESTS) {
            let _ = std::fs::remove_dir_all(p);
        }
    }

    /// 끝난 완성본: 결과만 dest 로 옮기고(영상 = 파일 하나, 사진 = 폴더에 사진만 + 같이 만든 영상·궤적) 작업 폴더는 지움
    pub(super) fn finalize(&self, id: u64) -> Result<(), String> {
        let j = lock(&self.q).jobs.iter().find(|j| j.id == id).cloned().ok_or(vn::lang::tr("작업이 없습니다", "No such job"))?;
        let dest = PathBuf::from(j.dest.as_deref().ok_or(vn::lang::tr("결과 자리가 없습니다", "No result destination"))?);
        let made = PathBuf::from(j.output.as_deref().ok_or(vn::lang::tr("완성본 경로가 없습니다", "No final output path"))?);
        let dest = self.claim_dest(&j, &dest);
        let moved = self.move_results(&j, &made, &dest)?;
        self.drop_work(Path::new(&j.out));
        let mut q = lock(&self.q);
        if let Some(x) = q.jobs.iter_mut().find(|x| x.id == id) {
            x.moving_to = None;
            x.output = Some(dest.display().to_string());
            for k in ["after", "before", "trails_sdr", "video", "trails", "trails_still", "thumb"] {
                x.progress[k] = moved.get(k).cloned().unwrap_or(Value::Null);
            }
        }
        self.save(&q);
        Ok(())
    }

    /// 옮길 자리를 정해 작업 줄에 적어 둠. 넣은 뒤 같은 이름이 생겼을 수도 → 피함. 단 지난번 옮기다 실패했으면
    /// 그때 고른 자리에 마저(이미 옮긴 사진과 합침)
    fn claim_dest(&self, j: &Job, dest: &Path) -> PathBuf {
        let dest = match &j.moving_to {
            Some(d) => PathBuf::from(d),
            None => unique_path(dest),
        };
        let mut q = lock(&self.q);
        if let Some(x) = q.jobs.iter_mut().find(|x| x.id == j.id) {
            x.moving_to = Some(dest.display().to_string());
        }
        self.save(&q);
        dest
    }

    /// 완성본·같이 만든 영상·별 궤적을 dest 로, 마지막 그림은 앱 자료 thumbs 로 → 옮긴 것(진행 소식 키 → 새 경로)
    fn move_results(&self, j: &Job, made: &Path, dest: &Path) -> Result<serde_json::Map<String, Value>, String> {
        let s = |k: &str| j.progress[k].as_str().map(PathBuf::from);
        // 결과가 폴더 = 사진들(사진 묶음·영상 낱장), 파일 = 영상. 깜빡임 한 번 더 잡기면 2단계 결과(again/)
        let video = !made.is_dir();
        let io = |r: std::io::Result<()>, what: &str| r.map_err(|e| format!("{what}: {e}"));
        let mut moved = serde_json::Map::new();
        let stem = dest.file_stem().unwrap_or_default().to_string_lossy().into_owned();
        let side = |name: &str, from: &Path| -> PathBuf {
            let ext = from.extension().map(|e| format!(".{}", e.to_string_lossy())).unwrap_or_default();
            let dir = if video { dest.parent().map(Path::to_path_buf).unwrap_or_default() } else { dest.to_path_buf() };
            unique_path(&dir.join(format!("{stem}{name}{ext}")))
        };
        io(
            move_path(made, dest),
            if video { vn::lang::tr("완성본", "Final output") } else { vn::lang::tr("결과 사진", "Result photos") },
        )?;
        if let Some(v) = s("video").filter(|v| !video && v.is_file()) {
            let to = side("", &v);
            io(move_path(&v, &to), vn::lang::tr("같이 만든 영상", "Companion video"))?;
            moved.insert("video".into(), to.display().to_string().into());
        }
        for (k, name) in [("trails", "_trails"), ("trails_still", "_trails")] {
            if let Some(f) = s(k).filter(|f| f.is_file()) {
                let to = side(name, &f);
                io(move_path(&f, &to), vn::lang::tr("별 궤적", "Star trails"))?;
                moved.insert(k.into(), to.display().to_string().into());
            }
        }
        if let Some(t) = s("thumb").filter(|t| t.is_file()) {
            let to = self.thumbs.join(format!("job{}.jpg", j.id));
            if std::fs::create_dir_all(&self.thumbs).is_ok() && std::fs::copy(&t, &to).is_ok() {
                moved.insert("thumb".into(), to.display().to_string().into());
            }
        }
        Ok(moved)
    }
}
