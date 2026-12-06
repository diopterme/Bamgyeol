//! 사용자에게 보일 글의 언어: 한국어 OS 면 한국어, 아니면 영어.
//! 처음 물을 때 정해 `VN_LANG`(ko/en)에 적어 둠 → 띄우는 자식(vn-render)과 C++ 코어(`cpp/src/lang.h`)가 같은 언어를 씀.
//! 프로세스끼리 주고받는 표시(`오류:`·`멈춤`·`GPU_OOM_MARK`)는 언어와 상관없이 그대로 둠.
use std::sync::OnceLock;

pub fn ko() -> bool {
    static KO: OnceLock<bool> = OnceLock::new();
    *KO.get_or_init(|| {
        let ko = match std::env::var("VN_LANG") {
            Ok(v) => v == "ko",
            Err(_) => sys_locale::get_locale().is_none_or(|l| l.to_lowercase().starts_with("ko")),
        };
        // 다른 스레드가 뜨기 전(main 첫머리)에 부름
        std::env::set_var("VN_LANG", if ko { "ko" } else { "en" });
        ko
    })
}

/// 고정 글: `tr("멈췄습니다", "Stopped")`
pub fn tr(ko: &'static str, en: &'static str) -> &'static str {
    if self::ko() {
        ko
    } else {
        en
    }
}

/// 값이 든 글(format! 과 같은 꼴): `t!("{n}장 읽음", "Read {n} frames")`
#[macro_export]
macro_rules! t {
    ($ko:literal, $en:literal $(, $a:expr)* $(,)?) => {
        if $crate::lang::ko() { format!($ko $(, $a)*) } else { format!($en $(, $a)*) }
    };
}
