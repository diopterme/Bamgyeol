//! 메모리 계획: 통째·띠·16비트 보관과 동시 조각 수

use crate::disk::GB;
use crate::engine::{self, Settings};

// 메모리 계획: render_video.plan_memory 와 같은 식. 계수는 맥·윈도우에서 잰 최대에 MEM_MARGIN 을 곱한 값(docs/performance.md)

const BASE_GB: [f64; 2] = [1.0, 0.4]; // [통째, 띠]
const RGB_F32: f64 = 12.0; // 한 장 화소당 바이트: 색 3개 × 32비트 실수
const RGB_F16: f64 = 6.0; // 16비트로 줄여 들고 있을 때(compact)
pub(super) const FFMPEG_GB: f64 = 2.0;
const MEM_MARGIN: f64 = 1.1;
const GPU_EXTRA_GB: f64 = 0.6; // 통째만(띠는 GPU 판이 CPU 판보다 덜 씀)
                               // 맥 "놓은 메모리 바로 돌려주기"(MallocLargeCache=0)는 느려서 메모리가 빠듯할 때만(사용자 결정: 크기 말고 메모리로):
                               // 예상(조각 하나 × 동시 수)이 한도의 이만큼을 넘으면. 띠 계수는 바로 돌려주기를 켠 채 잰 값이라 끄면 약 1.36배를
                               // 쓸 수 있어 1/1.36 ≈ 0.73 보다 조금 낮게
pub(super) const GIVE_BACK_FROM: f64 = 0.7;
const AHEAD: f64 = 3.0; // 영상: 미리 읽는 장 1 + 받기 전 1 + 저장 기다리는 장 1
                        // 큰 장 통째 GPU 메모리(화소당 바이트, nvidia-smi 로 잼): 아껴 쓰기 = GPU_LEAN_BYTES + 장 수 × 12,
                        // 보통 = + 원본 남기기 장 수 × 12 + GPU_OVERLAP_BYTES(겹쳐 돌리기)
const GPU_LEAN_BYTES: f64 = 97.0;
const GPU_OVERLAP_BYTES: f64 = 80.0;
const GPU_BOOST_BYTES: f64 = 44.0; // 별 밝게 GPU 판 작업 평면 11장(마무리 때, 겹쳐 돌리면 다음 장 준비와 같이)
const GPU_USABLE: f64 = 0.9; // 카드 메모리 중 쓸 몫(화면·다른 앱 몫 남김)
                             // 맥(메모리를 GPU 와 같이 씀) 큰 장 통째 아껴 쓰기(화소당 바이트): 일 = 맞춘 이웃(장 수 − 1) × 12 + 이만큼, 도구 = djxl(+ JXL 로
                             // 저장하면 cjxl, 압축하는 동안 크게 잡음)
const UNIFIED_LEAN_BYTES: f64 = 79.0;
const DJXL_BYTES: f64 = 28.0;
const CJXL_BYTES: f64 = 49.0;
// 앱 안 JXL 저장(libjxl): 저장 일꾼이 든 RGB(12) + 압축 작업 몫(16)
const JXL_INAPP_BYTES: f64 = 28.0;

/// 사진 묶음: ffmpeg 대신 장마다 풀기(djxl·RAW 현상)·저장(cjxl 등) + 미리 푼 장·저장 기다리는 장. 화소당 바이트.
/// RAW 는 잰 값, 그 밖 형식은 JXL 잰 값으로 갈음. 일꾼 3명째부터 한 명당 IO_WORKER_EXTRA_BYTES 더.
const IO_WORKER_EXTRA_BYTES: f64 = 28.0;

fn photo_io_bytes(raw: bool, workers: usize) -> f64 {
    let base = match (raw, workers >= 2) {
        (true, false) => 26.0,
        (true, true) => 101.0,
        (false, false) => 89.0,
        (false, true) => 106.0,
    };
    base + workers.saturating_sub(2) as f64 * IO_WORKER_EXTRA_BYTES
}

/// 섞기 계산 작업 평면(화소당 바이트, 섞기 방식마다 잰 값)
fn work_bytes(strips: bool, kind: &str) -> f64 {
    if strips {
        return 92.0;
    }
    match kind {
        "reject" => 160.0, // 움직임 몫: 절반 크기 흐린 밝기 7장
        "mean" => 120.0,
        "echo" => 170.0, // 섬세하게 + 노이즈 σ 지도·바탕 사본
        "dust" => 165.0,
        _ => 145.0,
    }
}

fn uses_gpu(s: &Settings) -> bool {
    s.get("device") != "cpu" && engine::gpu_available()
}

/// 메모리 계획에 넣는 것
pub struct PlanInput<'a> {
    pub pixels: f64,
    pub settings: &'a Settings,
    pub limit_gb: f64,
    pub chunks: usize,
    pub workers: Option<usize>, // 주면 그 수를 넘지 않음
    pub strip_from_mpix: f64,   // 이 백만 화소 이상이면 띠 먼저
    pub source: &'a str,        // video / photo / raw (MediaInfo.kind)
    pub frames: usize,          // 돌릴 장 수(들고 있는 장은 이보다 많을 수 없음)
    pub gpu_gb: f64,            // 따로 달린 GPU 카드 메모리(0 = 없음·맥처럼 같이 씀)
    pub jxl_out: bool,          // 사진을 JXL 로 저장(cjxl 메모리 몫)
    pub io_workers: usize,      // 사진 풀기·저장 일꾼 중 많은 쪽(source::plan_io_workers)
}

/// 처리 방식 하나의 프로세스 메모리(GB)
#[derive(Clone, Copy)]
struct Mode {
    strips: bool,
    compact: bool,      // 영상 원본 장을 16비트로 보관
    hold: bool,         // 띠일 때 맞춘 이웃(실수 12바이트/화소)도 통째로 들고 있음
    unified_lean: bool, // 맥 큰 장 통째 아껴 쓰기(앞 장 마무리와 다음 장 준비를 안 겹침 → 겹치기 재료가 한 벌만)
}

fn process_gb(p: &PlanInput, m: Mode) -> f64 {
    let PlanInput { pixels, settings: s, source, frames, jxl_out, io_workers, .. } = *p;
    let Mode { strips, compact, hold, unified_lean } = m;
    let video = source == "video";
    let held = ((s.reach() + s.ahead() + 1) as usize).min(frames.max(1)) as f64;
    let aligned = if hold { (held - 1.0) * RGB_F32 } else { 0.0 };
    let ahead = if video { AHEAD } else { 0.0 };
    let io = if unified_lean && source == "photo" && io_workers == 1 {
        DJXL_BYTES
            + if !jxl_out {
                0.0
            } else if engine::jxl_available() {
                JXL_INAPP_BYTES
            } else {
                CJXL_BYTES
            }
    } else {
        photo_io_bytes(source == "raw", io_workers)
    };
    let tools = if video { FFMPEG_GB } else { pixels * io / GB };
    let kind = if s.flag("dust") || s.num("dark_fill") > 0.0 { "dust".to_string() } else { s.get("stack") };
    let gpu = if uses_gpu(s) && !strips { GPU_EXTRA_GB } else { 0.0 };
    let work = if unified_lean { (held - 1.0) * RGB_F32 + UNIFIED_LEAN_BYTES } else { work_bytes(strips, &kind) };
    (BASE_GB[strips as usize] + pixels * (held * if compact { RGB_F16 } else { RGB_F32 } + ahead * RGB_F32 + aligned + work) / GB)
        * MEM_MARGIN
        + tools
        + gpu
}

/// 큰 장 통째일 때 GPU 메모리 어림(GB)
fn gpu_whole_gb(pixels: f64, s: &Settings, lean: bool, frames: usize) -> f64 {
    let held = ((s.reach() + s.ahead() + 1) as usize).min(frames.max(1)) as f64;
    let more = if lean { 0.0 } else { held * RGB_F32 + GPU_OVERLAP_BYTES };
    let boost = if s.num("star_boost") > 1.0 { GPU_BOOST_BYTES } else { 0.0 };
    pixels * (GPU_LEAN_BYTES + held * RGB_F32 + more + boost) / GB
}

pub struct MemPlan {
    pub strips: bool,
    pub compact: bool,
    pub hold: bool,
    pub lean: bool, // 큰 장 통째 + GPU 메모리 아껴 쓰기
    pub workers: usize,
    pub need_gb: f64,
    pub over: bool,
}

/// 통째로 하나라도 들어가면 통째, 안 되면 띠(맞춘 이웃 들고), 띠, 띠+16비트 순(16비트는 영상 코드값만).
/// 큰 장은 띠부터 — 단 GPU 로만 돌 때 따로 달린 카드(gpu_gb)에 통째가 들어가면 통째(빠듯하면 아껴 쓰기),
/// 맥(gpu_gb = 0, 메모리를 같이 씀)은 아껴 쓰기 통째가 메모리 한도에 들면 통째.
pub fn plan_memory(p: &PlanInput) -> MemPlan {
    plan_with(p, true)
}

/// 메모리가 모자라 다시 돌릴 때: 통째 없이 띠만(GPU 카드 크기·띠 먼저 문턱은 안 봄 — 통째 길로 다시 돌면 또 실패)
pub fn plan_strips(p: &PlanInput) -> MemPlan {
    plan_with(&PlanInput { strip_from_mpix: 0.0, gpu_gb: 0.0, ..*p }, false)
}

fn plan_with(p: &PlanInput, allow_whole: bool) -> MemPlan {
    let PlanInput { pixels, settings: s, limit_gb, chunks, workers, strip_from_mpix, source, frames, gpu_gb, .. } = *p;
    let cap = workers.unwrap_or((cpu_count() / 2).max(1));
    let big = pixels >= strip_from_mpix * 1e6;
    let on_card = gpu_gb > 0.0 && s.get("device") == "gpu";
    // 맥(메모리를 GPU 와 같이 씀): 큰 장도 통째가 메모리에 들면 통째 — 앞 장 마무리와 다음 장 준비를 겹치지 않게(아껴 쓰기)
    let unified = gpu_gb == 0.0 && s.get("device") == "gpu" && engine::gpu_available();
    let lean_fits = |lean| on_card && gpu_whole_gb(pixels, s, lean, frames) <= gpu_gb * GPU_USABLE;
    let whole = if !allow_whole {
        None
    } else if !big || lean_fits(false) {
        Some(false)
    } else if lean_fits(true) || unified {
        Some(true)
    } else {
        None
    };
    // (띠, 16비트, 맞춘 이웃 들고)
    let strip_modes = [(true, false, true), (true, false, false), (true, true, false)];
    let modes = whole.map(|_| (false, false, false)).into_iter().chain(strip_modes);
    let mut last = (false, false, false, 0.0);
    for (strips, compact, hold) in modes.filter(|m| source == "video" || !m.1) {
        let need = process_gb(p, Mode { strips, compact, hold, unified_lean: !strips && unified && big });
        let fit = (limit_gb / need).floor() as usize;
        let lean = !strips && whole == Some(true);
        if fit >= 1 {
            return MemPlan { strips, compact, hold, lean, workers: fit.min(cap).min(chunks).max(1), need_gb: need, over: false };
        }
        last = (strips, compact, hold, need);
    }
    MemPlan { strips: last.0, compact: last.1, hold: last.2, lean: false, workers: 1, need_gb: last.3, over: true }
}

pub fn cpu_count() -> usize {
    std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1)
}

/// 이번 조각을 GPU 로? gpu: 있으면 늘 / cpu: 안 씀 / both: GPU 조각이 안 돌 때만
pub(super) fn chunk_on_gpu(s: &Settings, gpu_running: bool) -> bool {
    let dev = s.get("device");
    if dev == "cpu" || !engine::gpu_available() {
        return false;
    }
    dev == "gpu" || !gpu_running
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::render::STRIP_FIRST_MPIX;
    use serde_json::json;

    /// 계획 시험 입력: 일꾼 1명·조각 1개 기준(기계마다 다른 일꾼 수를 빼고 고정)
    fn plan_in<'a>(
        px: f64,
        s: &'a Settings,
        limit_gb: f64,
        source: &'a str,
        frames: usize,
        gpu_gb: f64,
        jxl_out: bool,
    ) -> PlanInput<'a> {
        PlanInput {
            pixels: px,
            settings: s,
            limit_gb,
            chunks: 1,
            workers: Some(1),
            strip_from_mpix: STRIP_FIRST_MPIX,
            source,
            frames,
            gpu_gb,
            jxl_out,
            io_workers: 1,
        }
    }
    /// 메모리가 모자라 다시 돌리는 계획은 장 크기·GPU 와 무관하게 늘 띠
    #[test]
    fn retry_plan_is_strips() {
        let s = Settings::from_json(&serde_json::json!({"device": "gpu"})).unwrap();
        for px in [3840.0 * 2160.0, 9126.0 * 5133.0] {
            assert!(plan_strips(&plan_in(px, &s, 12.0, "video", 100, 12.0, false)).strips);
            assert!(plan_strips(&plan_in(px, &s, 12.0, "photo", 100, 12.0, true)).strips);
        }
    }
    #[test]
    fn plan_matches_stage5() {
        // 계획 = 잰 최대 × MEM_MARGIN (일꾼 1명 기준으로 고정)
        let s = Settings::from_json(&serde_json::json!({"align": "sky", "device": "cpu", "window": 5})).unwrap();
        let need = |px: f64, src: &str| plan_memory(&plan_in(px, &s, 12.0, src, 100, 0.0, true));
        let k4 = need(4096.0 * 2304.0, "video");
        assert!(!k4.strips && (k4.need_gb - 5.4).abs() < 0.1, "4K {}", k4.need_gb);
        let k8 = need(8192.0 * 4608.0, "video");
        assert!(k8.strips && k8.hold && (k8.need_gb - 11.6).abs() < 0.1, "8K {}", k8.need_gb);
        // 맞춘 이웃(4장 × 12바이트)이 안 들어가면 16비트 보관 없는 띠
        let k8 = plan_memory(&plan_in(8192.0 * 4608.0, &s, 11.0, "video", 100, 0.0, false));
        assert!(k8.strips && !k8.hold && (k8.need_gb - 9.7).abs() < 0.1, "8K {}", k8.need_gb);
        // 16GB 맥(한도 12GB) RAW: '한도보다 큼' 경고가 괜히 뜨지 않음
        let raw = need(9568.0 * 6376.0, "raw");
        assert!(!raw.over && !raw.hold && (raw.need_gb - 11.4).abs() < 0.1, "RAW {}", raw.need_gb);
        let jxl = need(9126.0 * 5133.0, "photo");
        assert!(!jxl.over && !jxl.hold && (jxl.need_gb - 11.6).abs() < 0.1, "JXL {}", jxl.need_gb);
    }
    #[test]
    fn unified_whole_big() {
        // 16GB 맥(한도 12GB) GPU: 9.1K 5장을 TIFF 로 저장하면 아껴 쓰기 통째,
        // JXL 로 저장하면(cjxl 몫 더) 띠, 9.5K 7장은 띠
        if !engine::gpu_available() || engine::gpu_memory_gb() > 0.0 {
            return;
        }
        let plan = |js: serde_json::Value, px: f64| {
            plan_memory(&plan_in(px, &Settings::from_json(&js).unwrap(), 12.0, "photo", 100, 0.0, false))
        };
        let a = plan(json!({"device": "gpu", "window": 5}), 9126.0 * 5133.0);
        assert!(!a.strips && a.lean && !a.over && a.need_gb < 12.0, "9.1K {}", a.need_gb);
        let js = Settings::from_json(&json!({"device": "gpu", "window": 5})).unwrap();
        let j = plan_memory(&plan_in(9126.0 * 5133.0, &js, 12.0, "photo", 100, 0.0, true));
        assert!(j.strips, "9.1K JXL 저장");
        assert!(plan(json!({"device": "gpu", "window": 7}), 9504.0 * 5344.0).strips, "9.5K 7장");
        assert!(plan(json!({"device": "cpu", "window": 5}), 9126.0 * 5133.0).strips, "CPU 판은 띠");
    }
    #[test]
    fn big_whole_on_card() {
        // 12GB 카드: 8K 5장은 통째 / 9.5K 7장(별 밝게)은 아껴 써야 들어감
        let plan = |js: serde_json::Value, px: f64, gpu: f64| {
            plan_memory(&plan_in(px, &Settings::from_json(&js).unwrap(), 24.0, "photo", 20, gpu, true))
        };
        let a = plan(json!({"device": "gpu", "window": 5}), 7680.0 * 4320.0, 12.0);
        assert!(!a.strips && !a.lean, "8K 5장");
        let c = plan(json!({"device": "gpu", "window": 7, "star_boost": 3.0}), 9504.0 * 5344.0, 12.0);
        assert!(!c.strips && c.lean, "9.5K 7장");
        assert!(plan(json!({"device": "gpu", "window": 7}), 9504.0 * 5344.0, 8.0).strips, "8GB 카드");
        if engine::gpu_available() {
            // 맥(메모리 같이 씀, 한도 24GB): 큰 장도 아껴 쓰기 통째
            let m = plan(json!({"device": "gpu", "window": 5}), 7680.0 * 4320.0, 0.0);
            assert!(!m.strips && m.lean, "맥(메모리 나눠 씀)");
        }
        assert!(plan(json!({"device": "both"}), 7680.0 * 4320.0, 12.0).strips, "CPU 조각도 도는 판");
    }
}
