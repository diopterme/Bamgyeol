# 밤결 (Bamgyeol)

[English](README.md) · 한국어

밤하늘 영상과 타임랩스 사진 묶음의 노이즈를 지우는 맥·윈도우 앱이다. 앞뒤 여러 장을 맞춰 겹치는 것이 주 기능이고, 깜빡임 잡기, 별 밝게, 잡티 지우기도 한다.

## 할 수 있는 것

- 입력은 영상(ProRes, HEVC, H.264 등)과 사진 묶음 폴더(JXL, TIFF, PNG, JPG, HEIC, AVIF, RAW)다.
- 색은 sRGB, P3, Rec.2020을 다룬다. 밝기는 SDR, PQ(돌비비전 포함), HLG, 게인맵이고, 8·10·16비트다. 8K보다 큰 장은 띠로 나눠 계산한다.
- 겹치는 방식은 넷이다. 섬세하게(기본), 강하게, 평균, 잔상(지나간 장의 불빛을 옅게 남김).
- 맞추는 방식은 둘이다. 별 정렬은 하늘과 땅을 따로 맞춘다. 움직임 정렬은 작은 조각마다 맞춰서 카메라가 움직이는 영상에 쓴다.
- 영상은 ProRes(기본), HEVC, H.264로 저장한다. 사진은 HEIC, TIFF, PNG, JPG, JXL, AVIF로 저장한다. HDR 메타데이터, 색 태그, EXIF를 그대로 옮기고, 결과 이름에 `_denoised` 꼬리를 붙인다.
- GPU는 맥 Metal, 윈도우 CUDA(RTX 20 이상)를 쓴다. GPU가 없으면 CPU로 계산한다.
- 화면 탭은 열기, 정렬(하늘·땅 경계, 노이즈 재기), 섞기·미리보기(손잡이), 저장·작업, 환경설정 순이다. 작업 줄은 여러 작업을 차례로 렌더하고, 멈췄다 이어 할 수 있다.
- 그 컴퓨터에서 앱으로 쓰거나, 서버로 띄워 다른 기기 브라우저로 쓴다(아래 "원격으로 쓰기").
- 화면 글은 시스템 언어를 따른다. 한국어 시스템이면 한국어, 아니면 영어.

## 폴더

| 폴더 | 내용 |
|---|---|
| `cpp/` | C++20 계산 코어. GPU 코드는 `cpp/src/gpu/`, C 함수 묶음은 `cpp/capi/vn_c.h` |
| `rust/` | 크레이트 `vn`(입출력, 렌더 흐름, 메모리 계획)과 완성본 렌더러 `vn-render` |
| `app/` | 화면(Tauri 2 + React 19). 뒤쪽은 `app/src-tauri/src/`(`session/`, `jobs/`, `cmds/`, `server.rs`, `ws.rs`) |
| `lab/` | 파이썬 정답 구현과 실험·검증 도구 |
| `build/` | 빌드 찌꺼기 전부. 빌드가 만들고, git에 없다 |
| `release/` | 다 만든 맥 앱과 dmg. `mac.py`가 만들고, git에 없다 |

## 빌드

필요한 것:

- CMake, Rust(cargo), Node.js, tauri-cli 2
- 파이썬 venv `.venv`. `python3 -m venv .venv && .venv/bin/pip install -r lab/requirements.txt`
- 맥: `brew install pkgconf x264 x265 aom jpeg-xl libraw exiftool`. ffmpeg·ffprobe는 `mac.py`가 공식 원본에서 직접 빌드한다(`app/package/ffmpeg.py`, 쓰는 부품만 켬).
- 윈도우: ffmpeg, ffprobe, cjxl, djxl, exiftool, LibRaw, libheif 폴더를 `win.bat` 맨 위 변수로 알려 준다.

```sh
# C++ 파이썬 모듈(lab 시험용)
cmake -S cpp -B build/cpp -DPYTHON_EXE=$PWD/.venv/bin/python && cmake --build build/cpp -j8

# 렌더러, 결과는 build/rust/release/vn-render
cd rust && cargo build --release

# 앱(개발용, 앱 안에 도구 없음)
cd app && npm install && cargo tauri build
```

- 다른 사람에게 줄 맥 앱은 `python3 app/package/mac.py`로 만든다. `release/Bamgyeol.app`과 dmg가 나오고, 앱 안에 ffmpeg, JXL 도구, exiftool, vn-render와 함께 넣은 프로그램의 라이선스 글(`Contents/Resources/licenses`)이 들어간다. macOS 27.2 이상. 스크립트가 Developer ID로 서명하고 dmg를 애플 공증에 보낸다(`--no-notarize`면 서명까지만). `cargo tauri build`만 한 앱은 도구가 없어서 "ffprobe 실패"가 난다.
- 함께 넣은 프로그램의 원본 코드 묶음은 `python3 app/package/licenses.py`로 만든다(`release/bamgyeol-<판>-sources-macos.tar`). 앱을 나눠 줄 때 같은 Releases에 같이 올린다.
- 윈도우는 먼저 MSYS2 UCRT64 셸에서 `python app/package/windows.py`를 돌린다. ffmpeg를 빌드하고 libheif 도구와 라이선스 글을 `build/app/winparts`에 모으고, 원본 코드 묶음 `release/bamgyeol-<판>-sources-windows.tar`를 만든다. 그 뒤 `app\package\win.bat`이 NSIS 설치 파일 `Bamgyeol_<판>_x64-setup.exe`를 만든다. 사용자 폴더에 설치되고, 조용히 설치하려면 `/S`를 붙인다. 화면 파일 `build/dist`와 npm 라이선스 글 `build/npm-licenses`(`python3 app/package/licenses.py npm`)는 맥에서 만들어 옮긴다.
- 그냥 `cargo build`로 앱을 만들면 화면 파일이 빠져서 앱이 개발 서버를 찾는다. tauri-cli 없이 만들려면 `cargo build --release --features tauri/custom-protocol`.
- 설정 키는 `lab/jobs.py` 한 곳에서 정한다. 고친 뒤 `lab/gen_settings.py`를 돌려 `cpp/src/settings.h`를 다시 만들고, C++와 Rust를 다시 빌드한다. `gen_settings.py --check`는 둘이 맞는지만 본다.

## 실행

- 앱은 맥 `release/Bamgyeol.app`, 윈도우는 시작 메뉴 "Bamgyeol"이다.
- 렌더러만 쓸 때는 `vn-render all <영상 파일|사진 폴더> <출력 폴더> [--settings JSON] [--format …] [--video prores|hevc|h264] …`. 옵션 전체는 `vn-render all --help`, 설정 표는 `vn-render schema`.
- 계산 없이 화면만 보려면 `cd app && npm run dev` 후 `http://localhost:5173/?demo=adj`.

## 원격으로 쓰기 (서버)

서버 컴퓨터(맥, 윈도우)에서 창 없이 뒤에서 돌리고, 다른 기기 브라우저로 같은 화면을 쓴다. 계산, 원본, 결과는 모두 서버에 있고, 브라우저는 미리보기 그림만 받는다.

```sh
# 맥
release/Bamgyeol.app/Contents/MacOS/Bamgyeol --server            # 포트 바꾸기: --port 8000
# 윈도우(까만 창 없이 뒤에서 돎)
"%LOCALAPPDATA%\Bamgyeol\Bamgyeol.exe" --server
```

- 다른 기기 브라우저에서 `http://<서버 주소>:7480`으로 접속한다.
- 켠 주소와 오류는 앱 자료 폴더의 `server.log`에 남는다. 맥 `~/Library/Application Support/kr.vn.app/`, 윈도우 `%APPDATA%\kr.vn.app\`.
- 끌 때는 맥 `Ctrl+C` 또는 `pkill -f "Bamgyeol --server"`, 윈도우 `taskkill /IM Bamgyeol.exe`.
- 한 컴퓨터에서는 앱과 서버 중 하나만 켜진다. 나중에 켠 쪽은 "밤결이 이미 켜져 있습니다"를 띄우고 끝난다.
- 작업 줄과 앱 자료는 앱과 같은 곳을 쓴다. 서버를 켜면 기다리던 작업이 바로 돈다.
- 원격에서는 파일과 폴더를 서버 드라이브에서 고른다. 끌어 놓기와 "결과 보기/폴더" 단추는 없다. 환경설정과 최근 연 것은 브라우저마다 따로 저장된다. 브라우저를 새로 고쳐도 열린 원본, 보던 탭, 하늘 붓칠이 그대로 남는다(서버를 껐다 켜면 사라짐).
- 휴대폰 세로 화면(폭 760 이하)에서는 그림이 위, 손잡이가 아래로 쌓이고 두 손가락으로 확대한다.
- 서버는 동시 요청 64개까지 받고, 넘으면 503을 돌려준다.
- 윈도우는 처음 켤 때 방화벽에서 허용해야 다른 기기가 붙는다.

> **주의**: 접속 열쇠(로그인)가 없다. 주소를 아는 누구나 서버 파일을 보고 결과를 쓸 수 있다. 내부망이나 테일스케일로만 쓰고, 포트포워딩이나 역방향 프록시로 인터넷에 열지 말 것.

## 시험

```sh
cd rust && cargo test                        # 엔진·렌더러(미리보기와 완성본 값 차이 0, 화면 규칙 대조 등)
cd app/src-tauri && cargo test --release     # 앱 뒤쪽(열기, 하늘 본, 서버, 폴더 훑기)
cd app && npm run check && npm run lint      # 화면 타입 검사, ESLint
cd app && npm run check:rules                # 화면이 따로 적은 규칙이 rust/tests/ui_rules.json 과 같은지
cd lab && ../.venv/bin/python check_all.py   # 파이썬 정답 검사
cd lab && ../.venv/bin/python cpp_bridge.py check_all.py   # 같은 검사를 C++ 코어로
```

- 렌더 전체 확인은 `lab/golden.py`다. 고정 입력으로 설정 조합마다 `vn-render`를 돌려 화소 해시를 남기고(`make`), 코드를 고친 뒤 같은지 본다(`check`). 입력은 `sample/`과 `lab/out/`에 있어 git에 없다.
- 앱 자동 시험은 화면이 스스로 열기, 미리보기, 정렬 탭, 작업 줄을 눌러 보고 한 줄씩 적는다(`app/src/auto.ts`).
  ```sh
  VN_APP_AUTO=<원본> VN_APP_AUTO_OUT=<출력 폴더> VN_APP_AUTO_LOG=<기록 파일> release/Bamgyeol.app/Contents/MacOS/Bamgyeol
  ```
  같은 환경 변수로 `--server --port 7481`을 켜고 크롬(`--headless=new --user-data-dir=<빈 폴더> http://127.0.0.1:7481/`)으로 붙으면 원격 방식으로 같은 시험이 돈다. 끝나면 앱과 서버가 스스로 꺼진다.

## 라이선스

밤결은 [GNU GPL v3 이상](LICENSE) 조건의 자유 소프트웨어다. 누구나 쓰고, 고치고, 나눌 수 있다. 고친 것을 나눌 때는 그 코드도 같은 조건으로 공개해야 한다. 아무 보증 없이 나눠 준다.

앱에는 [FFmpeg](https://ffmpeg.org)(GPLv3 빌드)와 FFmpeg·JXL 도구·LibRaw·ExifTool 같은 부품이 들어 있고, 부품마다 자기 조건이 있다. 조건 글은 앱 안 licenses 폴더에, 원본 코드는 [Releases](https://github.com/diopterme/bamgyeol/releases)에 앱과 같이 있다.
