//! 화면 명령(dispatch 가 부름): 원본·미리보기, 준비 탭 하늘·노이즈, 작업 줄, 자동 시험
pub mod auto;
pub mod noise;
pub mod open;
pub mod queue;
pub mod sky;

use crate::session::Session;
use crate::util::lock;
use crate::{App, Res};

pub fn with_session<T>(st: &App, f: impl FnOnce(&mut Session) -> Res<T>) -> Res<T> {
    let mut g = lock(&st.session);
    let s =
        g.as_mut().ok_or(vn::lang::tr("열린 원본이 없거나 아직 여는 중입니다", "No source is open, or it is still opening"))?;
    f(s)
}
