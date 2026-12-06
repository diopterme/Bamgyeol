# 밤결 (Bamgyeol)

밤하늘 영상과 타임랩스 사진 묶음의 노이즈를 지우는 맥·윈도우 앱. 앞뒤 여러 장을 맞춰 겹치는 것이 주 기능이고, 깜빡임 잡기·별 밝게·잡티 지우기·별 궤적을 함께 한다.

## 할 수 있는 것

- **입력**: 영상(ProRes·HEVC·H.264 등), 사진 묶음 폴더(JXL·TIFF·PNG·JPG·HEIC·AVIF·RAW)
- **색·밝기**: sRGB·P3·Rec.2020, SDR·PQ(돌비비전 포함)·HLG·게인맵, 8·10·16비트. 8K 이상도 처리(띠로 나눠 계산)
- **저장**: 영상 ProRes(기본)·HEVC·H.264, 사진 HEIC·TIFF·PNG·JPG·JXL·AVIF. HDR 메타·색 태그·EXIF 유지, 결과 이름 꼬리 `_denoised`
- **GPU**: 맥 Metal, 윈도우 CUDA(RTX 20 이상). GPU 가 없으면 CPU 로
- **화면**: 열기 → 준비(하늘·땅 경계, 노이즈 재기) → 조정(미리보기 + 손잡이) → 저장·작업 줄(여러 작업을 차례로 렌더, 멈춤·이어하기)
- **두 가지 방식**: 그 컴퓨터에서 앱으로 쓰기, 또는 서버로 띄워 다른 기기 브라우저로 쓰기(아래 "원격으로 쓰기")

## 폴더

| 폴더 | 내용 |
|---|---|
| `cpp/` | C++20 계산 코어(GPU `cpp/src/gpu/`), C 함수 묶음 `cpp/capi/vn_c.h` |
| `rust/` | 크레이트 `vn`(입출력·렌더 흐름·메모리 계획) + 완성본 렌더러 `vn-render` |
| `app/` | 화면(Tauri 2 + React 19). 뒤쪽 `app/src-tauri/src/`(`main`·`session`·`jobs`·`server`·`ws`) |
| `lab/` | 파이썬 정답 구현 + 실험·검증 도구 |
| `gui_spike/` | 기술 시험 코드 |
| `build/` | 빌드 찌꺼기 전부(만들어짐, git 에 없음) |
| `release/` | 다 만든 맥 앱·dmg(만들어짐, git 에 없음) |

## 빌드

필요한 것: CMake, Rust(cargo), Node.js, tauri-cli 2, 파이썬 venv(`.venv`: numpy·scipy·scikit-image·rawpy·pybind11). 바깥 도구 ffmpeg·ffprobe·cjxl·djxl·exiftool(맥은 brew, RAW 는 `brew install libraw`).

```sh
# C++ 파이썬 모듈(lab 시험용)
cmake -S cpp -B build/cpp -DPYTHON_EXE=$PWD/.venv/bin/python && cmake --build build/cpp -j8

# 렌더러 → build/rust/release/vn-render
cd rust && cargo build --release

# 앱(개발용, 앱 안에 도구 없음)
cd app && npm install && cargo tauri build
```

- **사람에게 줄 맥 앱은 `python3 app/package/mac.py`** → `release/Bamgyeol.app` + dmg(앱 안에 ffmpeg·JXL 도구·exiftool·vn-render 를 넣음, macOS 27.2 이상, 서명 없음). `cargo tauri build` 만 한 앱은 도구가 빠져 "ffprobe 실패" 가 난다.
- 윈도우 설치 파일: `app\package\win.bat` → NSIS `Bamgyeol_<판>_x64-setup.exe`(사용자 폴더에 설치, 조용히 설치 `/S`).
- 그냥 `cargo build` 로 앱을 만들면 화면 파일이 안 들어가 개발 서버를 찾는다. CLI 없이 만들려면 `cargo build --release --features tauri/custom-protocol`.
- 설정 키는 `lab/jobs.py` 한 곳에서 정한다 → `lab/gen_settings.py` 가 `cpp/src/settings.h` 를 만든다. 고친 뒤 다시 돌리고 C++·Rust 를 다시 빌드.

## 실행

- **앱**: `release/Bamgyeol.app`(맥) / 시작 메뉴 "Bamgyeol"(윈도우)
- **렌더러만**: `vn-render all <영상 파일|사진 폴더> <출력 폴더> [--settings JSON] [--format …] [--video prores|hevc|h264] …` — 옵션 전체는 `vn-render` 소스(`rust/src/main.rs`), 설정 표는 `vn-render schema`
- **화면만 흉내**(계산 없음): `cd app && npm run dev` → `http://localhost:5173/?demo=adj`

## 원격으로 쓰기 (서버)

서버 컴퓨터(맥·윈도우)에서 창 없이 뒤에서 돌리고, 다른 기기 브라우저로 같은 화면을 쓴다. 계산·원본·결과는 모두 서버에 있고, 브라우저에는 미리보기 그림만 온다.

```sh
# 맥
release/Bamgyeol.app/Contents/MacOS/Bamgyeol --server            # 포트 바꾸기: --port 8000
# 윈도우(까만 창 없이 바로 뒤에서 돎)
"%LOCALAPPDATA%\Bamgyeol\Bamgyeol.exe" --server
```

- 접속: 다른 기기 브라우저에서 `http://<서버 주소>:7480`
- 켠 주소·오류: 앱 자료 폴더의 `server.log`(맥 `~/Library/Application Support/kr.vn.app/`, 윈도우 `%APPDATA%\kr.vn.app\`)
- 끄기: 맥 `Ctrl+C` 또는 `pkill -f "Bamgyeol --server"`, 윈도우 `taskkill /IM Bamgyeol.exe`
- **한 컴퓨터에선 앱·서버 중 하나만** 켜진다. 나중에 켠 쪽은 "밤결이 이미 켜져 있습니다" 를 알리고 끝난다.
- 작업 줄·앱 자료는 앱과 같은 곳을 쓴다. 서버를 켜면 기다리던 작업이 바로 돈다.
- 원격에서 다른 점: 파일·폴더는 **서버 드라이브**에서 고른다(고르기 창이 서버를 훑음). 끌어 놓기와 "결과 보기/폴더" 단추는 없다. 환경설정·최근 연 것은 브라우저마다 따로 저장된다.
- 윈도우는 처음 켤 때 방화벽에서 허용해야 다른 기기가 붙을 수 있다.

> **주의**: 접속 열쇠(로그인)가 없다. **내부망이나 테일스케일로만** 쓰고, 포트포워딩·역방향 프록시로 인터넷에 열지 말 것. 주소를 아는 누구나 서버 파일을 보고 결과를 쓸 수 있다.

## 시험

```sh
cd rust && cargo test                     # 엔진·렌더러(미리보기 = 완성본 값 차이 0 등)
cd app/src-tauri && cargo test --release  # 앱 뒤쪽(열기·하늘 본·서버 소식·폴더 훑기)
cd app && npm run check                   # 화면 타입 검사
cd lab && ../.venv/bin/python check_all.py   # 파이썬 정답 검사(cpp_bridge.py check_all.py = 같은 검사를 C++ 로)
```

- **앱 자동 시험**: 화면이 스스로 열기·미리보기·준비 탭·작업 줄을 눌러 보고 한 줄씩 적는다(`app/src/auto.ts`).
  ```sh
  VN_APP_AUTO=<원본> VN_APP_AUTO_OUT=<출력 폴더> VN_APP_AUTO_LOG=<기록 파일> release/Bamgyeol.app/Contents/MacOS/Bamgyeol
  ```
  같은 환경 변수로 `--server --port 7481` 을 켜고 크롬(`--headless=new --user-data-dir=<빈 폴더> http://127.0.0.1:7481/`)으로 붙으면 원격 방식으로 같은 시험이 돈다. 끝나면 앱·서버가 스스로 끝난다.
