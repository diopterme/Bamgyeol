//! 사진 묶음(타임랩스 낱장) 읽기·쓰기 — lab/photo_seq.py·media_in.read_image·media_out.write_image 와 같은 길.
//! 읽기: JXL(djxl)·TIFF·PNG·JPG·HEIC/AVIF(맥 sips, 윈도우 heif-dec) → R'G'B' 실수, RAW 는 엔진(LibRaw)이 고장 점 고쳐 현상.
//! 쓰기: 원본 이름·형식(RAW 는 16비트 TIFF), JXL(cjxl)·TIFF·PNG·JPG·HEIC(맥 sips, 윈도우 heif-enc)·AVIF(ffmpeg) + 촬영 정보(exiftool).
mod exif;
mod read;
mod write;

use std::path::Path;
use std::process::Command;

use crate::engine::Result;

pub use exif::kill_exiftools;
pub use read::{list_photos, matrix_of, read_image, PhotoSource, Rgb};
pub use write::{out_ext, output_settings, write_image, OutSettings, Quality, Target};

pub const RAW_EXT: [&str; 8] = ["arw", "cr2", "cr3", "nef", "dng", "raf", "orf", "rw2"];
const PHOTO_EXT: [&str; 8] = ["jxl", "tif", "tiff", "png", "jpg", "jpeg", "heic", "avif"];
pub const FPS: &str = "30"; // 미리보기 영상 속도(사진엔 속도가 없음)
pub const SMALL_WIDTH: i32 = 512; // 분석용: 폭이 이 언저리가 되게 칸 평균
const TOOL_ERROR_CHARS: usize = 400; // 도구 오류 글은 이만큼만 남김

fn ext_of(p: &Path) -> String {
    p.extension().map(|e| e.to_string_lossy().to_lowercase()).unwrap_or_default()
}

fn run(cmd: &mut Command, what: &str) -> Result<Vec<u8>> {
    let out = cmd.output().map_err(|e| crate::t!("{what} 를 실행할 수 없습니다: {e}", "Could not run {what}: {e}"))?;
    if !out.status.success() {
        return Err(crate::t!("{what} 실패: {}", "{what} failed: {}", crate::tool_error_tail(&out.stderr, TOOL_ERROR_CHARS)));
    }
    Ok(out.stdout)
}
