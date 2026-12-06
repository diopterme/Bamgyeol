//! 미리보기 그림을 로컬 WebSocket 으로(윈도우 기본). 윈도우 웹뷰는 큰 바이트 응답이 느려 WebSocket 이 더 빠름.
//! 한 메시지가 크면 웹뷰가 멈춤 → 4MB 조각으로.
//! 약속: 화면이 글 {"token", "id", 요청…} → 여기서 글 {"id", "len"} 또는 {"id", "err"} 다음 이진 조각들(합 len 바이트).
use std::net::TcpListener;

use tungstenite::Message;

use crate::cmds::open::{region_bytes, RegionReq};
use crate::Ctx;

const CHUNK: usize = 4 << 20;

/// 127.0.0.1 임의 포트에 열고 (포트, 열쇠). 열쇠를 아는 이 앱 화면만 받음
pub fn start(st: Ctx) -> Result<(u16, String), Box<dyn std::error::Error>> {
    let listener = TcpListener::bind("127.0.0.1:0")?;
    let port = listener.local_addr()?.port();
    let token = format!("{:016x}{:016x}", random_u64(), random_u64());
    let tk = token.clone();
    std::thread::spawn(move || {
        for stream in listener.incoming().flatten() {
            let (st, tk) = (st.clone(), tk.clone());
            std::thread::spawn(move || serve(&st, stream, &tk));
        }
    });
    Ok((port, token))
}

/// 맞히기 어려운 수: RandomState 는 프로세스마다 운영체제 난수로 열쇠를 정함(새 의존성 없이)
fn random_u64() -> u64 {
    use std::hash::{BuildHasher, Hasher};
    let mut h = std::collections::hash_map::RandomState::new().build_hasher();
    h.write_u64(std::process::id() as u64);
    h.finish()
}

fn serve(st: &Ctx, stream: std::net::TcpStream, token: &str) {
    let Ok(mut ws) = tungstenite::accept(stream) else { return };
    loop {
        let Ok(msg) = ws.read() else { return };
        let Message::Text(text) = msg else { continue };
        let Ok(v) = serde_json::from_str::<serde_json::Value>(text.as_str()) else { continue };
        if v["token"].as_str() != Some(token) {
            return; // 모르는 쪽: 끊음
        }
        let id = v["id"].clone();
        let res = serde_json::from_value::<RegionReq>(v).map_err(|e| e.to_string()).and_then(|r| region_bytes(st, r));
        let head = match &res {
            Ok(b) => serde_json::json!({"id": id, "len": b.len()}),
            Err(e) => serde_json::json!({"id": id, "err": e}),
        };
        if ws.send(Message::text(head.to_string())).is_err() {
            return;
        }
        if let Ok(b) = res {
            for c in b.chunks(CHUNK) {
                if ws.send(Message::binary(c.to_vec())).is_err() {
                    return;
                }
            }
        }
    }
}
