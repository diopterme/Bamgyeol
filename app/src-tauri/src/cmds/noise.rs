//! 준비 탭 노이즈 명령: 장마다 기록 재기·재는 곳·고정, 기록 파일 쓰기·읽기
use serde_json::{json, Value};
use vn::engine;

use super::with_session;
use crate::session;
use crate::util::{framed, write_bytes};
use crate::{Ctx, Res};

/// 노이즈 기록(준비 탭): 장 t 의 자동 기록과 네모로 맞춘 기록. boxes = [[x, y, w, h], …](장 좌표)
pub fn noise_profiles(st: &Ctx, t: usize, settings: Value, boxes: Vec<[i32; 4]>) -> Res<Value> {
    with_session(st, |sess| {
        let s = session::settings_for(&sess.src, &settings)?;
        let b: Vec<(i32, i32, i32, i32)> = boxes.iter().map(|v| (v[0], v[1], v[2], v[3])).collect();
        sess.profiles(&s, t, &b)
    })
}

/// 노이즈 자동으로 재는 곳(장 t): 앞 8바이트 = 칸 높이·폭, 뒤 = 8×8 화소 칸마다 1 = 잼
pub fn noise_spots(st: &Ctx, t: usize, settings: Value) -> Res<Vec<u8>> {
    with_session(st, |sess| {
        let s = session::settings_for(&sess.src, &settings)?;
        let (v, h, w) = sess.noise_spots(&s, t)?;
        Ok(framed(&[h, w], &v))
    })
}

/// 손으로 잰 기록을 미리보기에 고정(null = 자동으로)
pub fn noise_fix(st: &Ctx, data: Option<Vec<f64>>) -> Res<()> {
    with_session(st, |s| s.fix_profiles(data.as_deref()))
}

/// 기록 → JSON 파일(lab/noise_tools 와 같은 모양). path 가 없으면 앱 자료 폴더 noise/ 에 새 이름으로 → 쓴 경로.
/// 서버 모드에선 같은 망 누구나 부르므로 .json 만 씀(저장 창도 .json 만 고름)
pub fn noise_write(st: &Ctx, data: Vec<f64>, meta: Value, path: Option<String>) -> Res<String> {
    if data.len() != engine::profile_len() {
        return Err(vn::lang::tr("노이즈 기록 크기가 다릅니다", "The noise record has a different size").into());
    }
    let path = match path {
        Some(p) if !is_json(&p) => {
            return Err(vn::t!(
                "{p}: 노이즈 기록은 .json 파일로만 저장합니다",
                "{p}: noise records can only be saved as .json files"
            ))
        }
        Some(p) => std::path::PathBuf::from(p),
        None => {
            let dir = st.data.join("noise");
            std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
            let ms = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_millis()).unwrap_or(0);
            dir.join(format!("noise_{ms}.json"))
        }
    };
    let v = engine::profiles_to_json(&data, meta);
    write_bytes(&path, serde_json::to_string_pretty(&v).map_err(|e| e.to_string())?.as_bytes())?;
    Ok(path.display().to_string())
}

fn is_json(path: &str) -> bool {
    std::path::Path::new(path).extension().is_some_and(|e| e.eq_ignore_ascii_case("json"))
}

/// JSON 파일 → 기록(검사)
pub fn noise_read(path: String) -> Res<Value> {
    let b = std::fs::read(&path).map_err(|e| format!("{path}: {e}"))?;
    let v: Value =
        serde_json::from_slice(&b).map_err(|e| vn::t!("노이즈 기록 형식 오류: {e}", "Noise record format error: {e}"))?;
    Ok(json!({"data": engine::profiles_from_json(&v)?, "meta": v["meta"]}))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn noise_write_only_json() {
        assert!(is_json("/a/b/noise.json") && is_json("C:\\x\\N.JSON"));
        assert!(!is_json("/home/me/.zshrc") && !is_json("/a/noise") && !is_json("/a/noise.json.txt"));
    }
}
