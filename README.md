# 밤결 (Bamgyeol)

[English](README.en.md) · 한국어

밤하늘 영상과 타임랩스 사진 묶음의 노이즈를 지우는 맥·윈도우 앱입니다. 앞뒤 여러 장을 맞춰 겹칩니다. 깜빡임 잡기, 별 밝게, 잡티 지우기도 합니다.

![왼쪽 원본, 오른쪽 밤결 결과](.github/readme/before_after.jpg)

은하수 부분을 3배로 키운 그림입니다. 왼쪽이 원본, 오른쪽이 밤결 기본 설정 결과입니다. 별은 남고 자글자글한 노이즈만 줄었습니다. 이 문서의 그림은 모두 밤결로 만든 진짜 결과입니다.

## 받기

새 판은 [Releases](https://github.com/diopterme/Bamgyeol/releases/latest)에서 받을 수 있습니다.

| 시스템 | 파일 | 필요한 것 |
|---|---|---|
| 맥 | `Bamgyeol_<판>_aarch64.dmg` | Apple Silicon, macOS 27.2 이상 |
| 윈도우 | `Bamgyeol_<판>_x64-setup.exe` | 64비트 윈도우. NVIDIA 그래픽 카드(RTX 20 이상)가 있으면 씁니다 |

- 맥에서는 dmg를 열고 밤결을 응용 프로그램 폴더로 끌어 놓으면 됩니다. 서명과 공증이 되어 있습니다.
- 윈도우에서는 설치 파일을 실행하면 됩니다. 사용자 폴더에 설치되고 관리자 권한은 필요 없습니다. 설치 파일에 서명이 없어 SmartScreen 경고가 뜰 수 있습니다. 이때는 "추가 정보"를 누른 뒤 "실행"을 누르면 됩니다.

## 쓰는 법

탭 다섯 개를 왼쪽부터 차례로 거칩니다.

### 1. 열기

영상 파일이나 사진 폴더를 고르거나 창에 끌어 놓습니다. 가운데 장 그림과 크기, 장 수, 색 정보가 보이고, 다 열리면 정렬 탭으로 넘어갑니다.

![열기 탭](.github/readme/ko_open.jpg)

### 2. 정렬

맞추는 방식을 고르고, 하늘과 땅이 제대로 나뉘었는지 봅니다. 주황으로 칠한 곳이 하늘이고 노란 선이 경계입니다. 틀린 곳은 왼쪽 도구 막대의 붓과 지우개로 고칩니다. 노이즈 크기는 자동으로 재고, 원하면 네모로 직접 잴 수 있습니다.

![정렬 탭](.github/readme/ko_align.jpg)

### 3. 섞기·미리보기

섞는 방식과 겹칠 장 수 같은 손잡이를 정합니다. 그림 가운데 선을 끌면 원본(왼쪽)과 결과(오른쪽)를 비교할 수 있고, 휠로 확대합니다. 아래 장면 줄에서 다른 장으로 옮겨 볼 수 있습니다. 손잡이마다 ⓘ를 누르면 그림 설명이 뜹니다.

![섞기·미리보기 탭](.github/readme/ko_blend.jpg)

### 4. 저장·작업

형식(영상은 ProRes, HEVC, H.264, 사진은 JXL, TIFF 등)과 저장할 곳을 정하고 작업 줄에 넣습니다. 작업은 위에서부터 하나씩 돌고, 멈췄다가 나중에 이어 할 수 있습니다.

![저장·작업 탭](.github/readme/ko_save.jpg)

### 5. 환경설정

저장 기본값, 계산 장치, 메모리 한도, 색 테마를 정합니다. 정보 칸에서 판과 라이선스를 볼 수 있습니다.

![환경설정 탭](.github/readme/ko_settings.jpg)

## 정렬: 겹치기 전에 장을 맞춥니다

밤결은 앞뒤 장을 겹쳐 노이즈를 줄입니다. 그런데 별은 하늘을 따라 조금씩 움직이고, 카메라가 움직이면 땅도 움직입니다. 맞추지 않고 겹치면 별과 불빛이 줄처럼 늘어납니다. 그래서 겹치기 전에 장마다 위치를 맞춥니다. 방식은 둘입니다.

**별 정렬(기본).** 삼각대에 고정한 카메라로 찍은 장면에 씁니다. 하늘만 별을 따라 맞추고, 땅은 그대로 둡니다. 하늘과 땅의 경계는 정렬 탭에서 확인하고 고칩니다.

![왼쪽 맞추지 않음, 오른쪽 별 정렬](.github/readme/align_star.jpg)

7장을 평균 낸 하늘을 3배로 키웠습니다. 왼쪽은 맞추지 않아 별마다 점선이 생겼고, 오른쪽은 별 정렬로 별이 점으로 남았습니다.

**움직임 정렬.** 모션 타임랩스처럼 카메라가 움직이는 장면에 씁니다. 그림을 작은 조각으로 나눠 조각마다 따로 맞추므로, 땅과 하늘이 서로 다르게 움직여도 됩니다.

![왼쪽 맞추지 않음, 오른쪽 움직임 정렬](.github/readme/align_motion.jpg)

카메라가 옆으로 도는 장면에서 7장을 평균 낸 땅을 3배로 키웠습니다. 왼쪽은 마을 불빛이 옆으로 번졌고, 오른쪽은 움직임 정렬로 또렷합니다.

카메라가 움직이는데 별 정렬을 고르면 정렬 탭에 노란 줄로 알려 줍니다.

## 섞는 방식: 맞춘 장을 어떻게 겹칠지 정합니다

노이즈는 장마다 다른 자리에서 튀므로 여러 장을 겹치면 줄어듭니다. 문제는 차 불빛, 비행기, 구름처럼 장마다 달라지는 것입니다. 섞는 방식은 이런 것을 어떻게 다룰지에 따라 넷으로 나뉩니다.

아래 그림은 차가 지나가는 굽은 길의 같은 장을 방식만 바꿔 만든 것입니다. 겹칠 장 수는 기본값 7장입니다.

| 원본 | 섬세하게 (기본) | 강하게 |
|---|---|---|
| ![원본](.github/readme/blend_orig.jpg) | ![섬세하게](.github/readme/blend_fine.jpg) | ![강하게](.github/readme/blend_strong.jpg) |
| **평균** | **잔상** | |
| ![평균](.github/readme/blend_average.jpg) | ![잔상](.github/readme/blend_echo.jpg) | |

- **섬세하게(기본).** 지금 장과 비슷한 화소만 골라 겹칩니다. 움직이는 것은 지금 장 모습 그대로 두고 노이즈만 줄입니다. 대부분의 밤하늘 장면에 맞습니다.
- **강하게.** 앞뒤 장과 크게 다른 화소를 빼고 겹칩니다. 잠깐 지나가는 차 불빛, 비행기, 위성이 지워집니다.
- **평균.** 모든 장을 그대로 평균 냅니다. 움직이는 것은 반투명하게 겹쳐 보입니다.
- **잔상.** 지금 장은 그대로 두고, 지나간 6장을 한 장마다 옅게 해서 밝은 불빛만 남깁니다. 불빛이 꼬리를 끕니다. 기본으로는 노이즈를 지우지 않고, 세부의 "섬세 모드"를 켜면 노이즈도 지웁니다.

어느 방식이든 "겹칠 장 수"를 늘리면 노이즈가 더 줄고 계산이 오래 걸립니다.

## 그 밖의 기능

- 영상(ProRes, HEVC, H.264 등)이나 사진 묶음 폴더(JXL, TIFF, PNG, JPG, HEIC, AVIF, RAW)를 엽니다.
- 색은 sRGB, P3, Rec.2020, 밝기는 SDR, PQ(돌비비전 포함), HLG, 게인맵을 다루고, 8·10·16비트를 다룹니다. 8K보다 큰 장은 띠로 나눠 계산합니다.
- 화면 전체 깜빡임과 부분 깜빡임을 잡습니다.
- 영상은 ProRes(기본), HEVC, H.264로, 사진은 HEIC, TIFF, PNG, JPG, JXL, AVIF로 저장합니다. HDR 메타데이터, 색 태그, EXIF를 그대로 옮기고, 결과 이름 끝에 `_denoised`를 붙입니다.
- 맥은 Metal, 윈도우는 CUDA로 GPU 계산을 합니다. 맞는 GPU가 없으면 CPU로 계산합니다.
- 서버로 띄워 다른 기기 브라우저에서 쓸 수 있습니다.
- 한국어 시스템에서는 한국어, 그 밖에서는 영어로 보입니다.

### 명령줄

`vn-render`는 앱이 작업마다 돌리는 렌더러입니다. 따로 돌릴 수도 있습니다.

```sh
vn-render all <영상 파일 또는 사진 폴더> <출력 폴더> [--settings JSON] [--format jxl|tiff|...] [--video prores|hevc|h264]
vn-render all --help   # 옵션 전체
vn-render schema       # 설정 전체와 기본값
```

### 원격으로 쓰기

한 컴퓨터에서 밤결을 서버로 띄우고, 다른 기기 브라우저에서 같은 화면을 열 수 있습니다. 계산은 서버가 하고, 원본과 결과도 서버에 있습니다. 브라우저는 미리보기 그림만 받습니다.

```sh
# 맥
/Applications/Bamgyeol.app/Contents/MacOS/Bamgyeol --server     # 포트 바꾸기: --port 8000
# 윈도우(까만 창 없이 뒤에서 돎)
"%LOCALAPPDATA%\Bamgyeol\Bamgyeol.exe" --server
```

- 브라우저에서 `http://<서버 주소>:7480`을 열면 됩니다.
- 서버는 켠 주소와 오류를 앱 자료 폴더의 `server.log`에 적습니다. 그 폴더는 맥 `~/Library/Application Support/kr.vn.app/`, 윈도우 `%APPDATA%\kr.vn.app\`입니다.
- 끌 때는 맥에서 `Ctrl+C`나 `pkill -f "Bamgyeol --server"`, 윈도우에서 `taskkill /IM Bamgyeol.exe`를 씁니다.
- 한 컴퓨터에서는 밤결이 하나만 켜집니다. 앱이나 서버가 이미 켜져 있으면 나중에 켠 쪽이 끝납니다.
- 서버는 앱과 작업 줄을 같이 쓰고, 켜지면 기다리던 작업을 바로 돌립니다.
- 브라우저에서는 서버 드라이브의 파일을 고릅니다. 끌어 놓기와 "결과 보기" 단추는 원격에서 쓸 수 없습니다. 페이지를 새로 고쳐도 열린 원본, 보던 탭, 하늘 붓칠은 서버를 다시 켤 때까지 남습니다.
- 휴대폰 세로 화면에서는 그림이 위, 손잡이가 아래에 있습니다. 두 손가락으로 확대할 수 있습니다.
- 윈도우는 처음 켤 때 방화벽에서 밤결을 허용해야 다른 기기가 붙을 수 있습니다.

> **주의.** 서버에는 로그인이 없습니다. 주소에 닿는 누구나 서버 파일을 보고 결과를 쓸 수 있습니다. 내부망이나 테일스케일 같은 사설망에서만 쓰고, 인터넷에는 열지 마세요.

## 소스에서 빌드하기

### 필요한 것

- CMake, Rust(cargo), Node.js, tauri-cli 2.
- 시험 도구용 파이썬 가상 환경: `python3 -m venv .venv && .venv/bin/pip install -r lab/requirements.txt`.
- 맥: `brew install pkgconf x264 x265 aom svt-av1 jpeg-xl libraw exiftool`.
- 윈도우: Visual Studio C++ 도구, CUDA 툴킷, ffmpeg 빌드용 MSYS2. 나머지 도구 폴더는 `app/package/win.bat` 맨 위에 적혀 있습니다.

### 빌드

```sh
# C++ 코어를 파이썬 모듈로(lab 시험용)
cmake -S cpp -B build/cpp -DPYTHON_EXE=$PWD/.venv/bin/python && cmake --build build/cpp -j8

# 렌더러, 결과는 build/rust/release/vn-render
cd rust && cargo build --release

# 개발용 앱, 앱 안에 도구 없음
cd app && npm install && cargo tauri build
```

`cargo tauri build`만 한 앱에는 ffmpeg가 없어 "ffprobe 실패"로 멈춥니다. 다른 사람에게 줄 앱은 아래 묶기 스크립트로 만듭니다.

그냥 `cargo build`로 앱을 만들면 화면 파일이 빠져서 앱이 개발 서버를 찾습니다. tauri-cli 없이 만들려면 `cargo build --release --features tauri/custom-protocol`을 쓰면 됩니다.

계산 없이 화면만 고칠 때는 `cd app && npm run dev`를 돌리고 `http://localhost:5173/?demo=adj`를 열면 됩니다.

설정 키는 `lab/jobs.py`에서 정합니다. 고친 뒤에는 `lab/gen_settings.py`로 `cpp/src/settings.h`를 다시 만들고, C++와 Rust를 다시 빌드해야 합니다.

### 묶기

맥:

```sh
python3 app/package/mac.py                # release/Bamgyeol.app과 dmg, 서명·공증
python3 app/package/mac.py --no-notarize  # 서명까지만
python3 app/package/licenses.py           # release/bamgyeol-<판>-sources-macos.tar
```

`mac.py`는 ffmpeg를 공식 원본에서 밤결이 쓰는 부품만 켜서 빌드합니다(`app/package/ffmpeg.py`). ffmpeg, JXL 도구, exiftool, vn-render를 앱 안에 넣고, 함께 넣은 부품의 라이선스 글을 `Contents/Resources/licenses`에 넣습니다. 서명에는 Developer ID 인증서가 필요하고, 공증은 키체인 프로필 `notary`를 씁니다.

윈도우:

1. 맥에서 `python3 app/package/licenses.py npm`을 돌린 뒤, `build/dist`와 `build/npm-licenses`를 윈도우 쪽 폴더로 옮깁니다.
2. MSYS2 UCRT64 셸에서 `python app/package/windows.py`를 돌립니다. ffmpeg를 빌드하고 libheif 도구와 라이선스 글을 `build/app/winparts`에 모으고, `release/bamgyeol-<판>-sources-windows.tar`를 만듭니다.
3. `app\package\win.bat`을 돌리면 NSIS 설치 파일 `Bamgyeol_<판>_x64-setup.exe`가 나옵니다. 조용히 설치하려면 설치 파일에 `/S`를 붙입니다.

원본 코드 묶음 두 개는 앱과 같은 Releases에 올립니다.

## 폴더 구성

| 폴더 | 내용 |
|---|---|
| `cpp/` | C++20 계산 코어. GPU 코드는 `cpp/src/gpu/`, C API는 `cpp/capi/vn_c.h` |
| `rust/` | 크레이트 `vn`(입출력, 렌더 흐름, 메모리 계획)과 렌더러 `vn-render` |
| `app/` | 화면(Tauri 2, React 19). 뒤쪽은 `app/src-tauri/src/`, 묶기 스크립트는 `app/package/` |
| `lab/` | 파이썬 정답 구현과 시험 도구 |
| `build/` | 빌드 결과, git에 없음 |
| `release/` | 다 만든 앱, 설치 파일, 원본 코드 묶음, git에 없음 |

## 시험

```sh
cd rust && cargo test                        # 엔진·렌더러
cd app/src-tauri && cargo test --release     # 앱 뒤쪽
cd app && npm run check && npm run lint      # 화면 타입 검사, ESLint
cd app && npm run check:rules                # 화면 규칙이 rust/tests/ui_rules.json과 같은지
cd lab && ../.venv/bin/python check_all.py   # 파이썬 정답 검사
cd lab && ../.venv/bin/python cpp_bridge.py check_all.py   # 같은 검사를 C++ 코어로
```

렌더 전체는 `lab/golden.py`로 확인합니다. `make`는 고정 입력으로 설정 조합마다 `vn-render`를 돌려 화소 해시를 적고, `check`는 새 빌드를 그 해시와 비교합니다. 입력은 `sample/`과 `lab/out/`에 있고 git에는 없습니다.

앱 자동 시험은 원본을 열고, 미리보기를 띄우고, 정렬 탭과 작업 줄을 거치며 단계마다 한 줄씩 적습니다(`app/src/auto.ts`).

```sh
VN_APP_AUTO=<원본> VN_APP_AUTO_OUT=<출력 폴더> VN_APP_AUTO_LOG=<기록 파일> release/Bamgyeol.app/Contents/MacOS/Bamgyeol
```

같은 시험을 원격으로 돌리려면 같은 환경 변수와 `--server --port 7481`로 앱을 켜고, 헤드리스 크롬(`--headless=new --user-data-dir=<빈 폴더>`)으로 `http://127.0.0.1:7481/`을 열면 됩니다. 시험이 끝나면 앱이 꺼집니다.

## 라이선스

밤결은 [GNU GPL v3 이상](LICENSE) 조건의 자유 소프트웨어입니다. 누구나 쓰고, 고치고, 나눌 수 있습니다. 고친 것을 나눌 때는 그 원본 코드도 같은 조건으로 공개해야 합니다. 아무 보증 없이 나눠 드립니다.

앱에는 [FFmpeg](https://ffmpeg.org)(GPLv3 빌드)와 JXL 도구, LibRaw, ExifTool 같은 다른 프로그램이 들어 있고, 프로그램마다 자기 라이선스를 따릅니다. 라이선스 글은 앱 안 licenses 폴더에 있고, 원본 코드는 [Releases](https://github.com/diopterme/Bamgyeol/releases)의 원본 코드 묶음에 있습니다.
