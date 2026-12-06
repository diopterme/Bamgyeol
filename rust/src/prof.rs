//! 단계별 시간 재기(Rust 쪽): VN_PROF 가 있으면 구간 합·횟수를 모아 조각 끝에 찍음(엔진 쪽은 C++ prof.cpp).
use std::collections::BTreeMap;
use std::sync::{Mutex, OnceLock};
use std::time::Instant;

static TIMES: Mutex<BTreeMap<&'static str, (f64, u64)>> = Mutex::new(BTreeMap::new());

fn on() -> bool {
    static ON: OnceLock<bool> = OnceLock::new();
    *ON.get_or_init(|| std::env::var_os("VN_PROF").is_some())
}

/// f 를 돌리며 걸린 시간을 name 에 더함(꺼져 있으면 그냥 f)
pub fn time<R>(name: &'static str, f: impl FnOnce() -> R) -> R {
    if !on() {
        return f();
    }
    let t0 = Instant::now();
    let r = f();
    let mut m = TIMES.lock().unwrap();
    let e = m.entry(name).or_insert((0.0, 0));
    e.0 += t0.elapsed().as_secs_f64();
    e.1 += 1;
    r
}

pub fn report(tag: &str) {
    if !on() {
        return;
    }
    // 찍고 비움: 프로세스 하나가 조각을 이어 돌 때 조각마다 그 조각 몫만
    for (k, (s, n)) in std::mem::take(&mut *TIMES.lock().unwrap()).iter() {
        println!("[rs_prof] {tag} {k:<28} {s:9.3} {n:6}");
    }
}
