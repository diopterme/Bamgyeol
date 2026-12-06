//! 화면(app/src/outdef.ts)이 미리 보여 주는 저장 형식 = vn-render 가 실제로 저장하는 것인지, 같은 표(ui_rules.json)로 대조.
//! 표의 job = 화면이 작업 줄에 넣는 vn-render 옵션(화면 쪽은 `npm run check:rules` 가 같은 표로 봄).
use serde_json::Value;
use vn::media::{video_output_to, MediaInfo, VideoPick};
use vn::photo::{output_settings, Quality, Target};

fn info_of(c: &Value) -> MediaInfo {
    let i = &c["info"];
    let s = |k: &str| i[k].as_str().unwrap().to_string();
    let n = |k: &str| i[k].as_u64().unwrap();
    MediaInfo {
        width: n("width") as usize,
        height: n("height") as usize,
        fps: 30.0,
        fps_str: "30/1".into(),
        frames: 100,
        bits: n("bits") as u32,
        primaries: s("primaries"),
        transfer: s("transfer"),
        matrix: "bt709".into(),
        full_range: false,
        kind: s("kind"),
        format: s("format"),
        peak: None,
        untagged: vec![],
    }
}

fn quality() -> Quality {
    Quality { jxl_effort: 4, jxl_distance: 2.0, jpg: 95, heic: 90, avif_crf: 20, avif_speed: 6 }
}

#[test]
fn ui_out_rules_match_engine() {
    let table: Value = serde_json::from_str(include_str!("ui_rules.json")).unwrap();
    let mut bad = Vec::new();
    for c in table["out"].as_array().unwrap() {
        let (name, info, job) = (c["name"].as_str().unwrap(), info_of(c), &c["job"]);
        let opt = |k: &str| job[k].as_str().map(str::to_string);
        let num = |k: &str| job[k].as_u64().map(|v| v as u32);
        if !c["photo"].is_null() {
            let t = Target {
                format: opt("format"),
                primaries: opt("photo_color"),
                transfer: opt("photo_tone"),
                bits: num("photo_bits"),
            };
            match output_settings(&info, &t, quality()) {
                Ok((o, _)) => {
                    let got =
                        serde_json::json!({"target": o.target, "primaries": o.primaries, "transfer": o.transfer, "bits": o.bits});
                    if got != c["photo"] {
                        bad.push(format!("{name} 사진: 표 {} ↔ 엔진 {got}", c["photo"]));
                    }
                }
                Err(e) => bad.push(format!("{name} 사진: 엔진 오류 {e}")),
            }
        }
        if !c["video"].is_null() {
            let pick = VideoPick {
                target: job["video"].as_str(),
                bits: num("video_bits"),
                color: job["video_color"].as_str(),
                tone: job["video_tone"].as_str(),
                profile: job["video_profile"].as_str(),
                crf: num("video_crf"),
            };
            match video_output_to(&info, &pick) {
                Ok((v, _)) => {
                    let crf = if v.target == "prores" { Value::Null } else { v.crf.into() }; // ProRes 는 화질 숫자 안 씀
                    let got = serde_json::json!({"target": v.target, "bits": v.bits, "primaries": v.primaries,
                                                 "transfer": v.transfer, "profile": v.profile, "crf": crf});
                    if got != c["video"] {
                        bad.push(format!("{name} 영상: 표 {} ↔ 엔진 {got}", c["video"]));
                    }
                }
                Err(e) => bad.push(format!("{name} 영상: 엔진 오류 {e}")),
            }
        }
    }
    assert!(bad.is_empty(), "화면 규칙 표와 엔진이 다름(app/src/outdef.ts 도 같이 볼 것):\n{}", bad.join("\n"));
}
