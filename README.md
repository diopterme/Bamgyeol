# 밤결 (Bamgyeol)

[English](README.en.md) · 한국어

밤하늘 영상과 타임랩스 사진의 노이즈를 지우는 맥·윈도우 앱입니다. 앞뒤로 이어진 사진 여러 장에서 별과 땅의 위치를 맞춘 뒤 겹쳐서 노이즈를 줄입니다. 타임랩스의 깜빡임을 없애거나 별을 밝게 하고, 위성 줄 같은 잡티를 지울 수도 있습니다.

![위는 사진 전체, 아래는 세 곳을 키운 원본과 밤결 결과](.github/readme/ko_noise.jpg)

4K 영상을 기본 설정으로 처리한 결과입니다. 노란 네모 세 곳을 5배로 키웠고 왼쪽이 원본, 오른쪽이 밤결입니다. 노이즈는 원본의 11~14%로 줄었습니다. 키운 그림은 노이즈가 잘 보이도록 양쪽을 똑같이 밝게 했습니다.

## 받기

최신 버전은 [Releases](https://github.com/diopterme/Bamgyeol/releases/latest)에서 받을 수 있습니다.

| 시스템 | 파일 | 필요한 것 |
|---|---|---|
| 맥 | `Bamgyeol_<버전>_aarch64.dmg` | Apple Silicon, macOS 27.2 이상 |
| 윈도우 | `Bamgyeol_<버전>_x64-setup.exe` | 64비트 윈도우. NVIDIA 그래픽 카드(RTX 20 이상)가 있으면 계산에 씁니다 |

- 맥에서는 dmg를 열고 밤결을 응용 프로그램 폴더로 끌어 놓으면 됩니다. 서명과 공증이 되어 있습니다.
- 윈도우에서는 설치 파일을 실행하면 됩니다. 사용자 폴더에 설치되고 관리자 권한은 필요 없습니다. 설치 파일에 서명이 없어 SmartScreen 경고가 뜰 수 있습니다. 경고가 뜨면 "추가 정보"를 누른 뒤 "실행"을 누르세요.

## 노이즈를 지우는 원리

어두운 곳에서 찍은 사진에는 자글자글한 점이 생깁니다. 이 노이즈는 찍을 때마다 다른 자리에 나타나지만 별과 산은 그대로 있습니다. 그래서 여러 장을 겹쳐 평균을 내면 별과 산은 남고 노이즈는 흐려집니다.

![여러 장을 겹칠수록 노이즈가 줄어드는 애니메이션](.github/readme/ko_why.webp)

이 장면에서는 7장을 겹쳤을 때 노이즈가 원래의 43%로 줄었고, 남은 노이즈를 한 번 더 다듬자 12%가 됐습니다.

겹칠 장 수는 기본이 7장이고 바꿀 수 있습니다. 15장으로 늘려도 노이즈는 12%에서 11%로 조금 더 줄 뿐인데 시간은 약 1.9배 걸립니다.

## 정렬

겹치기 전에 사진마다 조금씩 다른 별과 땅의 위치를 맞춥니다. 카메라를 세워 두고 찍었다면 별 정렬을, 움직이면서 찍었다면 움직임 정렬을 고르세요.

### 별 정렬 (기본)

![별 정렬 애니메이션](.github/readme/ko_star.webp)

카메라를 세워 두면 산은 제자리에 있고 별만 조금씩 움직입니다. 그대로 겹치면 별이 줄처럼 늘어나고, 사진을 통째로 별에 맞추면 이번에는 산이 번집니다. 그래서 별 정렬은 하늘만 떼어 별이 포개지는 자리까지 옮기고 땅은 그대로 둡니다. 애니메이션에는 움직임이 잘 보이도록 7장마다 한 장씩 고른 사진을 썼습니다.

하늘과 땅의 경계는 앱이 찾아 줍니다. 정렬 탭에서 확인하고 틀린 곳은 붓과 지우개로 고치면 됩니다. 하늘 앞을 지나는 전깃줄과 전봇대는 앱이 따로 찾아 하늘에서 뺍니다.

### 움직임 정렬

![움직임 정렬 애니메이션](.github/readme/ko_motion.webp)

슬라이더나 회전 장치로 카메라를 움직이며 찍으면 땅도 함께 움직이고, 움직이는 방향과 거리가 화면 곳곳에서 다릅니다. 움직임 정렬은 사진을 작은 조각으로 나눠 조각마다 움직인 거리를 재고, 그만큼 되돌려 겹칩니다. 흔들리는 나무나 흘러가는 구름도 따라가지만 별 정렬보다 조금 느립니다.

애니메이션의 노란 화살표는 이 장면에서 잰 움직임을 11배 길게 그린 것입니다.

카메라가 움직였는데 별 정렬을 골랐다면 정렬 탭에 노란 줄로 알려 줍니다.

## 섞는 방식

별과 땅을 맞춰도 비행기, 위성, 차 불빛은 사진마다 다른 자리에 있습니다. 이런 빛을 어떻게 할지는 섞는 방식으로 정합니다.

| 방식 | 지나가는 빛 | 어울리는 장면 |
|---|---|---|
| 섬세하게 (기본) | 지금 사진에 찍힌 그대로 남음 | 대부분의 밤하늘 |
| 강하게 | 지워짐 | 비행기나 위성을 없애고 싶을 때 |
| 평균 | 희미한 줄이 여러 개 남음 | 지나가는 빛이 없고 빨리 끝내고 싶을 때 |
| 잔상 | 꼬리가 생김 | 차 불빛이나 비행기가 흐르는 느낌을 내고 싶을 때 |

아래 애니메이션은 모두 비행기가 지나가는 같은 장면입니다.

### 섬세하게

![섬세하게 애니메이션](.github/readme/ko_fine.webp)

앞뒤 사진을 지금 사진과 비교해 비슷한 부분만 섞습니다. 애니메이션에서 빨갛게 표시한 곳이 서로 달라서 뺀 부분입니다. 비행기는 지금 사진에 찍힌 그대로 남고, 하늘은 7장이 섞여 매끈해집니다.

### 강하게

![강하게 애니메이션](.github/readme/ko_strong.webp)

7장에서 같은 자리의 밝기를 비교하고, 한 장에서만 튀는 값은 깎아 낸 뒤 섞습니다. 비행기는 사진마다 자리가 달라 이 과정에서 지워집니다. 차 불빛이나 별똥별도 함께 지워지니 남기고 싶다면 섬세하게를 쓰세요.

### 평균

![평균 애니메이션](.github/readme/ko_average.webp)

비교하지 않고 7장을 똑같이 섞습니다. 가장 빠르지만 비행기가 희미한 줄로 여러 개 남습니다.

### 잔상

![잔상 애니메이션](.github/readme/ko_echo.webp)

비행기나 차가 지나온 길을 꼬리로 남깁니다. 지금 사진과 그 앞의 6장을 오래된 순서로 쌓는데, 한 장을 더할 때마다 앞서 쌓은 그림을 조금 어둡게 하고 자리마다 더 밝은 쪽을 남깁니다. 그래서 지금 찍힌 빛은 원래 밝기 그대로이고 오래된 빛일수록 흐립니다.

꼬리는 "잔상 길이"로 조절합니다. 기본값은 0.6인데, 이 장면은 하늘이 밝아 꼬리가 잘 보이지 않아서 0.9로 올렸습니다.

잔상은 섬세하게보다 노이즈가 많이 남습니다. 이 장면에서는 섬세하게가 원본의 12%, 잔상이 19%였습니다. "섬세 모드"를 켜면 더 줄어듭니다.

## 깜빡임, 별, 잡티

### 깜빡임 잡기

![부분 깜빡임을 칸마다 맞추는 애니메이션](.github/readme/ko_flicker.webp)

타임랩스는 사진마다 밝기가 조금씩 달라서 이어 보면 깜빡입니다. 밤결은 앞뒤 사진과 비교해 전체 밝기를 맞춘 다음, 화면을 칸으로 나눠 칸마다 한 번 더 맞춥니다. 비행기나 위성이 지나간 자리는 빼고 잽니다. 기본으로 켜져 있습니다.

애니메이션의 깜빡임은 알아보기 쉽게 일부러 크게 넣은 것입니다.

### 별 밝게

![왼쪽 끔, 오른쪽 별 밝게 3배](.github/readme/star_boost.jpg)

하늘은 거의 그대로 두고 별만 밝게 합니다. 최대 3배까지 올릴 수 있습니다. 왼쪽은 끈 상태, 오른쪽은 3배입니다.

### 잡티 지우기

![왼쪽 끔, 오른쪽 잡티 지우기 켬](.github/readme/dust.jpg)

위성 줄, 별똥별, 먼지처럼 한 장에만 찍힌 가는 줄과 점을 지웁니다. 왼쪽은 끈 상태, 오른쪽은 켠 상태입니다. 굵고 밝은 비행기는 남을 수 있는데, 그때는 섞는 방식을 강하게로 바꾸세요. 별 정렬에서만 쓸 수 있고 기본은 꺼져 있습니다.

## 쓰는 법

왼쪽 탭부터 차례로 진행합니다.

### 1. 열기

영상 파일이나 사진 폴더를 고르거나 창에 끌어 놓습니다. 가운데 장 그림과 크기, 장 수, 색 정보가 보이고, 다 열리면 정렬 탭으로 넘어갑니다.

![열기 탭](.github/readme/ko_open.jpg)

### 2. 정렬

맞추는 방식을 고르고, 하늘과 땅이 제대로 나뉘었는지 봅니다. 주황으로 칠한 곳이 하늘이고 노란 선이 경계입니다. 틀린 곳은 왼쪽 도구 막대의 붓과 지우개로 고칩니다. 노이즈 크기는 자동으로 재고, 원하면 네모로 직접 잴 수 있습니다.

![정렬 탭](.github/readme/ko_align.jpg)

### 3. 섞기·미리보기

섞는 방식과 겹칠 장 수 등을 정합니다. 그림 가운데 선을 끌면 원본(왼쪽)과 결과(오른쪽)를 비교할 수 있고, 휠로 확대합니다. 아래 장면 줄에서 다른 장으로 옮겨 볼 수 있습니다. 설정 옆의 ⓘ를 누르면 그림으로 된 설명이 나옵니다.

![섞기·미리보기 탭](.github/readme/ko_blend.jpg)

### 4. 저장·작업

형식(영상은 ProRes, HEVC, H.264, 사진은 JXL, TIFF 등)과 저장할 곳을 정하고 작업 줄에 넣습니다. 작업은 위에서부터 하나씩 돌고, 멈췄다가 나중에 이어 할 수 있습니다.

![저장·작업 탭](.github/readme/ko_save.jpg)

### 5. 환경설정

저장 기본값, 계산 장치, 메모리 한도, 색 테마를 정합니다. 정보 칸에서 버전과 라이선스를 볼 수 있습니다.

![환경설정 탭](.github/readme/ko_settings.jpg)

## 그 밖의 기능

- 영상(ProRes, HEVC, H.264 등)이나 사진 묶음 폴더(JXL, TIFF, PNG, JPG, HEIC, AVIF, RAW)를 엽니다.
- sRGB, P3, Rec.2020 색과 SDR, PQ(돌비비전 포함), HLG, 게인맵을 지원합니다. 8·10·16비트를 모두 지원합니다.
- 8K보다 큰 사진은 메모리에 맞게 띠로 나눠 계산합니다.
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
- 휴대폰 세로 화면에서는 그림이 위, 설정이 아래에 있습니다. 두 손가락으로 확대할 수 있습니다.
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
python3 app/package/licenses.py           # release/bamgyeol-<버전>-sources-macos.tar
```

`mac.py`는 ffmpeg를 공식 원본에서 밤결이 쓰는 부품만 켜서 빌드합니다(`app/package/ffmpeg.py`). ffmpeg, JXL 도구, exiftool, vn-render를 앱 안에 넣고, 함께 넣은 부품의 라이선스 글을 `Contents/Resources/licenses`에 넣습니다. 서명에는 Developer ID 인증서가 필요하고, 공증은 키체인 프로필 `notary`를 씁니다.

윈도우:

1. 맥에서 `python3 app/package/licenses.py npm`을 돌린 뒤, `build/dist`와 `build/npm-licenses`를 윈도우 쪽 폴더로 옮깁니다.
2. MSYS2 UCRT64 셸에서 `python app/package/windows.py`를 돌립니다. ffmpeg를 빌드하고 libheif 도구와 라이선스 글을 `build/app/winparts`에 모으고, `release/bamgyeol-<버전>-sources-windows.tar`를 만듭니다.
3. `app\package\win.bat`을 돌리면 NSIS 설치 파일 `Bamgyeol_<버전>_x64-setup.exe`가 나옵니다. 조용히 설치하려면 설치 파일에 `/S`를 붙입니다.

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
