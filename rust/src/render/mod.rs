//! 완성본 만들기(흘려 보내기) — lab/render_video.py 와 같은 순서·같은 값. 원본 = 영상 파일 또는 사진 폴더.
//! analyze: 작게 훑어 깜빡임 곱·하늘 지도 → <out>/analysis/
//! chunk  : [a, b) 장 → 영상은 <out>/chunks/NNNNN.mov(형식은 ProRes·HEVC·H.264, 이어 붙인 완성본은 .mov / .mp4), 사진은 <out>/frames/ (+ 비교용 SDR 미리보기 둘)
//! all    : analyze 후 조각들을 여러 프로세스로 돌리고 이어 붙임(끝난 조각은 건너뜀)
mod all;
mod analyze;
mod child;
mod chunk;
mod plan;
mod runner;
mod sky;

use crate::io;
use crate::media::MediaInfo;

pub use all::{run_all, save_cfg, user_threads, AllOpts};
pub use analyze::{analyze, read_sky_motion, steady_near, AnalyzeFiles};
pub use chunk::{chunk, ChunkRun};
pub use plan::{cpu_count, plan_memory, plan_strips, MemPlan, PlanInput};
pub use sky::{auto_sky_map_until, sky_edit_step, sky_grow, sky_map, sky_map_until, sky_shrink};

pub const CHUNK: usize = 48;
const STRIP_ROWS: i32 = 1024; // 띠 처리할 때 띠 높이(C++ RD_STRIP_ROWS)
                              // 논리 코어가 이보다 적은 기계: CPU 조각은 동시 1개, 사진 풀기·저장 일꾼도 1명씩
                              // (코어가 적으면 동시 조각이 거의 안 빨라지고 메모리만 늘어남)
pub const FEW_CORES: usize = 12;
pub const STRIP_FIRST_MPIX: f64 = 7680.0 * 4320.0 / 1e6; // 이 화소 수 이상이면 메모리가 남아도 띠 먼저(8K)
const PREVIEW_DOWN: usize = 2; // 미리보기 = 1/2 크기 SDR. 더 큰 장은 폭이 PREVIEW_WIDTH 언저리가 되게
const PREVIEW_WIDTH: f64 = 2048.0;
/// 앱이 vn-render all 에 주는 환경 변수: 원본 전체를 훑었으면 밝기를 여기에 남김(앱이 다음 작업에 --lumas 로)
pub const LUMAS_OUT_ENV: &str = "VN_LUMAS_OUT";
/// 앱이 vn-render all 에 주는 환경 변수: 계산 스레드 수(조각·분석 프로세스엔 인자로 넘김)
pub const THREADS_ENV: &str = "VN_THREADS";

fn preview_down(info: &MediaInfo) -> usize {
    PREVIEW_DOWN.max((info.width as f64 / PREVIEW_WIDTH).round_ties_even() as usize)
}

pub fn analysis_dir(out: &str) -> String {
    format!("{out}/analysis")
}
