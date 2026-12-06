// C++ 엔진(cpp/)을 cmake 로 정적 라이브러리(libvn)로 만들어 링크. 파이썬 모듈은 안 만듦.
// 윈도우 CUDA 판: 환경 변수 VN_CUDA=1 (CUDA 툴킷 경로는 CUDA_PATH).
// 빌드 스크립트는 빌드하는 컴퓨터에서 돌아 cfg!(…) 는 그 컴퓨터 기준 → 대상 OS 는 CARGO_CFG_TARGET_OS 로 봄
use std::env;
use std::path::{Path, PathBuf};
use std::process::Command;

fn run(cmd: &mut Command) {
    let st = cmd.status().unwrap_or_else(|e| panic!("{cmd:?} 실행 실패: {e}"));
    assert!(st.success(), "{cmd:?} 실패");
}

#[derive(Clone, Copy, PartialEq)]
enum Os {
    Windows,
    Mac,
    Other,
}

fn target_os() -> Os {
    match env::var("CARGO_CFG_TARGET_OS").as_deref() {
        Ok("windows") => Os::Windows,
        Ok("macos") => Os::Mac,
        _ => Os::Other,
    }
}

fn main() {
    let os = target_os();
    let cpp = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap()).join("../cpp");
    let build = PathBuf::from(env::var("OUT_DIR").unwrap()).join("cpp");
    let cuda = env::var("VN_CUDA").map(|v| v == "1").unwrap_or(false);
    build_engine(&cpp, &build, os, cuda);
    println!("cargo:rustc-link-search=native={}", build.display());
    println!("cargo:rustc-link-lib=static=vn");
    if os == Os::Mac {
        println!("cargo:rustc-link-lib=c++");
        println!("cargo:rustc-link-lib=framework=Metal");
        println!("cargo:rustc-link-lib=framework=Foundation");
    }
    let cache = std::fs::read_to_string(build.join("CMakeCache.txt")).unwrap_or_default();
    link_libraw(&cache, os);
    link_jxl(&cache, os);
    if cuda {
        let root = PathBuf::from(env::var("CUDA_PATH").expect("CUDA_PATH 가 필요합니다"));
        println!("cargo:rustc-link-search=native={}", root.join("lib/x64").display());
        println!("cargo:rustc-link-lib=static=cudart_static");
    }
    for d in ["src", "capi", "CMakeLists.txt"] {
        println!("cargo:rerun-if-changed={}", cpp.join(d).display());
    }
    println!("cargo:rerun-if-env-changed=VN_CUDA");
    println!("cargo:rerun-if-env-changed=LIBRAW_DIR");
    println!("cargo:rerun-if-env-changed=LIBJXL_DIR");
}

fn build_engine(cpp: &Path, build: &Path, os: Os, cuda: bool) {
    let mut cfg = Command::new("cmake");
    cfg.arg("-S").arg(cpp).arg("-B").arg(build).arg("-DCMAKE_BUILD_TYPE=Release");
    if os == Os::Windows {
        cfg.args(["-G", "Ninja"]);
    }
    if cuda {
        cfg.arg("-DVN_CUDA=ON");
    }
    run(&mut cfg);
    // cargo 가 정한 동시 작업 수(-j)를 따름
    let jobs = env::var("NUM_JOBS").unwrap_or_else(|_| "8".into());
    run(Command::new("cmake").arg("--build").arg(build).args(["--target", "vn", &format!("-j{jobs}")]));
}

/// cmake 캐시에서 찾은 라이브러리 경로(못 찾았으면 None)
fn cached_lib(cache: &str, key: &str) -> Option<PathBuf> {
    let pre = format!("{key}:FILEPATH=");
    cache.lines().find_map(|l| l.strip_prefix(pre.as_str())).filter(|v| !v.ends_with("NOTFOUND")).map(PathBuf::from)
}

/// 링크 이름: 맥 libraw_r.dylib → raw_r, 윈도우 libraw.lib → libraw(윈도우는 lib 를 안 떼어냄)
fn link_name(lib: &Path, os: Os) -> String {
    let stem = lib.file_stem().unwrap().to_string_lossy().into_owned();
    if os == Os::Windows {
        stem
    } else {
        stem.strip_prefix("lib").unwrap_or(&stem).to_string()
    }
}

/// RAW(LibRaw): cmake 가 찾았으면 그 라이브러리를 같이 링크
fn link_libraw(cache: &str, os: Os) {
    let Some(lib) = cached_lib(cache, "VN_LIBRAW_LIB") else { return };
    let dir = lib.parent().unwrap();
    println!("cargo:rustc-link-search=native={}", dir.display());
    println!("cargo:rustc-link-lib=dylib={}", link_name(&lib, os));
    if os == Os::Mac {
        println!("cargo:rustc-link-arg=-Wl,-rpath,{}", dir.display());
    }
}

/// JXL 저장(libjxl): cmake 가 찾았으면 같이 링크. 윈도우 = 정적 판(jxl.lib 등 + 딸린 것), 맥 = brew 동적 판
fn link_jxl(cache: &str, os: Os) {
    let keys: &[&str] = if os == Os::Windows {
        &[
            "VN_JXL_LIB",
            "VN_JXL_THREADS_LIB",
            "VN_JXL_DEP_jxl_cms",
            "VN_JXL_DEP_hwy",
            "VN_JXL_DEP_brotlienc",
            "VN_JXL_DEP_brotlidec",
            "VN_JXL_DEP_brotlicommon",
        ]
    } else {
        &["VN_JXL_LIB", "VN_JXL_THREADS_LIB"]
    };
    let mut rpaths = std::collections::BTreeSet::new();
    for key in keys {
        let Some(lib) = cached_lib(cache, key) else { continue };
        let dir = lib.parent().unwrap();
        println!("cargo:rustc-link-search=native={}", dir.display());
        let kind = if os == Os::Windows { "static" } else { "dylib" };
        println!("cargo:rustc-link-lib={kind}={}", link_name(&lib, os).split('.').next().unwrap());
        if os == Os::Mac && rpaths.insert(dir.to_path_buf()) {
            println!("cargo:rustc-link-arg=-Wl,-rpath,{}", dir.display());
        }
    }
}
