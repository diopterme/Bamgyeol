//! 작업 줄 시험(임시 폴더만 씀)
use super::*;

/// 남아 있는 시험 폴더 번호는 다시 안 씀 · 신호로 끝나면 그 까닭을 글로
#[test]
fn next_id_skips_left_tests_and_signal_reason() {
    let dir = std::env::temp_dir().join(format!("vn_jobs_{}", std::process::id()));
    std::fs::create_dir_all(dir.join("tests/job7")).unwrap();
    let jobs = Jobs::load(&dir);
    assert_eq!(jobs.q.lock().unwrap().next_id, 8);
    let _ = std::fs::remove_dir_all(&dir);
    #[cfg(unix)]
    {
        use super::run::end_reason;
        use std::os::unix::process::ExitStatusExt;
        assert!(end_reason(Some(std::process::ExitStatus::from_raw(9))).contains("신호 9"));
        assert_eq!(end_reason(Some(std::process::ExitStatus::from_raw(1 << 8))), "실패(종료 코드 1)");
    }
}

/// 깨진 작업 줄 파일은 비켜 두고 빈 줄로(다음 저장이 덮어쓰지 않게)
#[test]
fn broken_jobs_file_set_aside() {
    let dir = std::env::temp_dir().join(format!("vn_badjobs_{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    std::fs::write(dir.join("jobs.json"), b"[{\"id\": 1, ").unwrap();
    let jobs = Jobs::load(&dir);
    assert!(jobs.list().is_empty());
    let names: Vec<String> =
        std::fs::read_dir(&dir).unwrap().flatten().map(|e| e.file_name().to_string_lossy().into_owned()).collect();
    assert!(names.iter().any(|n| n.starts_with("jobs.json.bad-")) && !names.contains(&"jobs.json".to_string()));
    let _ = std::fs::remove_dir_all(&dir);
}

/// 결과 사진을 옮기다 실패하고 이어가면 처음 고른 폴더에 마저 옮김("결과_2" 로 갈리지 않음)
#[test]
fn finalize_resumes_into_same_dest() {
    let dir = std::env::temp_dir().join(format!("vn_fin_{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    let (work, dest) = (dir.join("work/frames"), dir.join("res"));
    std::fs::create_dir_all(&work).unwrap();
    std::fs::create_dir_all(&dest).unwrap();
    std::fs::write(dest.join("a.tif"), b"a").unwrap(); // 지난번에 옮겨진 것
    std::fs::write(work.join("b.tif"), b"b").unwrap(); // 남은 것
    let jobs = Jobs::load(&dir.join("data"));
    let j: Job = serde_json::from_value(serde_json::json!({
        "id": 1, "name": "x", "src": "x", "out": dir.join("work").display().to_string(),
        "dest": dest.display().to_string(), "moving_to": dest.display().to_string(),
        "settings": {}, "summary": "", "video_only": false, "state": "done",
        "progress": {}, "message": "", "output": work.display().to_string()
    }))
    .unwrap();
    jobs.q.lock().unwrap().jobs.push(j);
    jobs.finalize(1).unwrap();
    assert!(dest.join("a.tif").is_file() && dest.join("b.tif").is_file());
    assert!(!dir.join("res_2").exists());
    assert!(jobs.q.lock().unwrap().jobs[0].moving_to.is_none());
    let _ = std::fs::remove_dir_all(&dir);
}

/// 모든 고르기를 채운 작업의 명령줄: 같은 플래그가 두 번 없고, 플래그는 모두 vn-render(clap AllArgs)에 있음
#[test]
fn command_flags_known_once() {
    let dir = std::env::temp_dir().join(format!("vn_cmd_{}", std::process::id()));
    let jobs = Jobs::load(&dir);
    let j: Job = serde_json::from_value(serde_json::json!({
        "id": 1, "name": "x", "src": "/src.mov", "out": "/out", "settings": {"window": 7}, "summary": "",
        "format": "tiff", "mem_gb": 8.0, "workers": 2, "strip_from": 30.0, "threads": 4, "video": "hevc", "video_bits": 10,
        "video_color": "p3", "video_tone": "pq", "video_profile": "main10", "video_crf": 20, "noise": "/n.json",
        "lumas": "/nope.npy", "sky": "/s.npy", "sky_motion": "/m.json", "trails": "all", "trails_gap": false,
        "video_only": true, "photo_color": "p3", "photo_tone": "pq", "photo_bits": 16, "start": 3, "count": 5
    }))
    .unwrap();
    let c = jobs.command(&j);
    let args: Vec<String> = c.get_args().map(|a| a.to_string_lossy().into_owned()).collect();
    let flags: Vec<&str> = args.iter().map(String::as_str).filter(|a| a.starts_with("--")).collect();
    let mut once = flags.clone();
    once.sort();
    once.dedup();
    assert_eq!(once.len(), flags.len(), "같은 플래그 두 번: {flags:?}");
    let _ = std::fs::remove_dir_all(&dir);
    let Ok(main) = std::fs::read_to_string(concat!(env!("CARGO_MANIFEST_DIR"), "/../../rust/src/main.rs")) else { return };
    let known = all_args_flags(&main);
    assert!(known.len() > 20 && known.contains(&"--video-crf".to_string()), "AllArgs 를 못 읽음: {known:?}");
    assert!(flags.iter().all(|f| known.contains(&f.to_string())), "vn-render 에 없는 플래그: {flags:?} / {known:?}");
}

/// rust/src/main.rs 의 struct AllArgs 에서 #[arg(long …)] 필드 → "--이름"
fn all_args_flags(main: &str) -> Vec<String> {
    let body = &main[main.find("struct AllArgs {").unwrap_or(0)..];
    let body = &body[..body.find("\n}").unwrap_or(body.len())];
    let mut long = false;
    let mut out = Vec::new();
    for line in body.lines().map(str::trim) {
        if line.starts_with("#[arg(") {
            long = line.contains("long");
        } else if let Some((name, _)) = line.split_once(':').filter(|_| long && !line.starts_with("//")) {
            out.push(format!("--{}", name.trim().replace('_', "-")));
            long = false;
        }
    }
    out
}
