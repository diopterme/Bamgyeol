//! 화면용 진행 줄(vn-render all --progress json: stdout 에 한 줄 JSON씩)과 멈춤.
//! 멈춤 규약: 본 프로세스는 입력에 "stop" 줄이 오거나 입력이 닫히면 끝냄(코드 3). 조각·분석 프로세스는 본 프로세스가
//! 준 입력이 닫히면(본 프로세스가 끝나거나 죽으면) 바로 끝냄 → 혼자 남아 도는 조각·ffmpeg 이 없음. 끝난 조각은 다음에 이어함.
use std::io::BufRead;
use std::sync::atomic::{AtomicBool, Ordering};

pub const STOPPED_CODE: i32 = 3;

static JSON: AtomicBool = AtomicBool::new(false);
static LINES: AtomicBool = AtomicBool::new(false);

pub fn set_json(on: bool) {
    JSON.store(on, Ordering::Relaxed)
}

pub fn json() -> bool {
    JSON.load(Ordering::Relaxed)
}

/// 조각·분석 프로세스: 장마다·훑기 1% 마다 기계용 줄을 stdout 에(본 프로세스가 화면으로 넘김)
pub fn set_lines(on: bool) {
    LINES.store(on, Ordering::Relaxed)
}

pub fn lines() -> bool {
    LINES.load(Ordering::Relaxed)
}

thread_local! {
    static QUIET: std::cell::Cell<bool> = const { std::cell::Cell::new(false) };
}

/// 이 스레드의 say 를 끔(깜빡임 한 번 더 바로바로 고치기: 1단계와 같이 도는 2단계가 진행 줄을 흔들지 않게)
pub fn quiet_here(on: bool) {
    QUIET.with(|q| q.set(on))
}

/// 기계용이면 ev 한 줄, 아니면 사람용 글(비었으면 안 찍음)
pub fn say(human: &str, ev: serde_json::Value) {
    if QUIET.with(|q| q.get()) {
        return;
    }
    if json() {
        println!("{ev}");
    } else if !human.is_empty() {
        println!("{human}");
    }
}

/// 윈도우: 물려받은 입력·출력·오류 핸들이 상속 가능으로 남아 있으면 이 프로세스가 띄우는 모든 자식(조각 → exiftool·ffmpeg)이
/// 몰래 물려받음 → 그 손자가 살아 있는 동안 앱이 출력 끝을 못 봄. 자식에게 줄 땐 std 가 따로 복제해 넘기므로 꺼도 됨.
pub fn keep_std_handles_private() {
    #[cfg(windows)]
    {
        #[link(name = "kernel32")]
        extern "system" {
            fn GetStdHandle(id: u32) -> isize;
            fn SetHandleInformation(h: isize, mask: u32, flags: u32) -> i32;
        }
        const STD_INPUT: u32 = -10i32 as u32;
        const STD_OUTPUT: u32 = -11i32 as u32;
        const STD_ERROR: u32 = -12i32 as u32;
        const HANDLE_FLAG_INHERIT: u32 = 1;
        for id in [STD_INPUT, STD_OUTPUT, STD_ERROR] {
            let h = unsafe { GetStdHandle(id) };
            if h != 0 && h != -1 {
                unsafe { SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0) }; // 콘솔 등 안 되는 핸들은 그냥 둠
            }
        }
    }
}

fn exit_stopped() -> ! {
    crate::photo::kill_exiftools();
    std::process::exit(STOPPED_CODE);
}

/// 조각·분석 프로세스: 입력이 닫히면 끝냄
pub fn exit_when_stdin_closes() {
    std::thread::spawn(|| {
        let _ = std::io::copy(&mut std::io::stdin().lock(), &mut std::io::sink());
        exit_stopped();
    });
}

/// 화면이 부른 본 프로세스: "stop" 줄 또는 입력 닫힘 = 멈춤
pub fn stop_on_stdin() {
    std::thread::spawn(|| {
        for line in std::io::stdin().lock().lines() {
            match line {
                Ok(l) if l.trim() == "stop" => break,
                Ok(_) => {}
                Err(_) => break,
            }
        }
        say("", serde_json::json!({"ev": "stopped"}));
        exit_stopped();
    });
}
