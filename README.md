# Bamgyeol (밤결)

English · [한국어](README.ko.md)

Bamgyeol removes noise from night-sky videos and timelapse photo sequences on macOS and Windows. It aligns neighboring frames and stacks them. It can also remove flicker, brighten stars and remove specks.

## Download

Get the latest version from [Releases](https://github.com/diopterme/bamgyeol/releases/latest).

| System | File | Requirements |
|---|---|---|
| macOS | `Bamgyeol_<version>_aarch64.dmg` | Apple Silicon, macOS 27.2 or later |
| Windows | `Bamgyeol_<version>_x64-setup.exe` | 64-bit Windows. An NVIDIA GPU (RTX 20 series or newer) is used when present |

- On macOS, open the dmg and drag Bamgyeol into Applications. The app is signed and notarized.
- On Windows, run the installer. It installs into your user folder and needs no administrator rights. The installer is not signed, so SmartScreen may warn you. Click "More info", then "Run anyway".

## Features

- Opens a video (ProRes, HEVC, H.264 and others) or a folder of photos (JXL, TIFF, PNG, JPG, HEIC, AVIF, RAW).
- Supports sRGB, P3 and Rec.2020 color. Supports SDR, PQ (including Dolby Vision), HLG and gain maps, in 8, 10 or 16 bit.
- Processes frames larger than 8K in strips, so they fit in memory.
- Has four blend modes. Fine (the default) keeps moving things sharp. Strong also removes passing planes and satellites. Average takes the plain mean. Echo keeps fading trails of the lights in past frames.
- Has two alignment modes. Star align moves the sky and the ground separately. Motion align moves each small tile on its own, for shots where the camera moves.
- Saves videos as ProRes (default), HEVC or H.264, and photos as HEIC, TIFF, PNG, JPG, JXL or AVIF. It keeps HDR metadata, color tags and EXIF. Result names end with `_denoised`.
- Computes on the GPU with Metal on macOS and CUDA on Windows. Without a supported GPU it uses the CPU.
- Renders queued jobs one after another. You can pause a job and resume it later.
- Can run as a server, so you can use it from a browser on another device.
- Shows Korean on a Korean system and English on any other.

## Usage

The app has five tabs.

1. **Open.** Pick a video or a photo folder.
2. **Align.** Choose the alignment mode, check the sky and ground boundary, and measure the noise.
3. **Blend · Preview.** Set the blend mode and the other settings, and compare the result with the original.
4. **Save · Jobs.** Choose the format and the destination, and add the job to the queue.
5. **Settings.** Set the save defaults, the compute device, the memory limit and the color theme. The About section shows the version and the licenses.

### Command line

`vn-render` is the renderer the app runs for each job. You can also run it on its own.

```sh
vn-render all <video file or photo folder> <output folder> [--settings JSON] [--format jxl|tiff|...] [--video prores|hevc|h264]
vn-render all --help   # all options
vn-render schema       # all settings with their defaults
```

### Remote use

Start Bamgyeol as a server on one computer and open its screen in a browser on another device. The server does all the computing and keeps the sources and results. The browser receives only preview images.

```sh
# macOS
/Applications/Bamgyeol.app/Contents/MacOS/Bamgyeol --server     # another port: --port 8000
# Windows (runs in the background without a console window)
"%LOCALAPPDATA%\Bamgyeol\Bamgyeol.exe" --server
```

- Open `http://<server address>:7480` in the browser.
- The server writes its address and errors to `server.log` in the app data folder. That folder is `~/Library/Application Support/kr.vn.app/` on macOS and `%APPDATA%\kr.vn.app\` on Windows.
- Stop it with `Ctrl+C` or `pkill -f "Bamgyeol --server"` on macOS, and `taskkill /IM Bamgyeol.exe` on Windows.
- Only one Bamgyeol runs on a computer. If the app or the server is already running, the second one quits.
- The server shares the queue with the app and starts waiting jobs when it starts.
- In the browser you pick files on the server's drives. Drag and drop and the "show result" buttons do not work remotely. Reloading the page keeps the opened video or folder, the current tab and the sky brush strokes until the server restarts.
- On a phone in portrait, the picture is on top and the settings are below. Zoom with two fingers.
- On Windows, allow Bamgyeol in the firewall the first time so other devices can connect.

> **Warning.** The server has no login. Anyone who can reach the address can browse the server's files and write results. Use it only on a local network or a private network such as Tailscale. Do not expose it to the internet.

## Building from source

### Requirements

- CMake, Rust (cargo), Node.js and tauri-cli 2.
- A Python virtual environment for the test tools: `python3 -m venv .venv && .venv/bin/pip install -r lab/requirements.txt`.
- macOS: `brew install pkgconf x264 x265 aom svt-av1 jpeg-xl libraw exiftool`.
- Windows: Visual Studio C++ tools, the CUDA toolkit, and MSYS2 for building ffmpeg. The other tool folders are listed at the top of `app/package/win.bat`.

### Build

```sh
# C++ core as a Python module, for the lab tests
cmake -S cpp -B build/cpp -DPYTHON_EXE=$PWD/.venv/bin/python && cmake --build build/cpp -j8

# Renderer, written to build/rust/release/vn-render
cd rust && cargo build --release

# App for development, without the bundled tools
cd app && npm install && cargo tauri build
```

An app built with `cargo tauri build` alone has no ffmpeg and stops with an ffprobe error. To build an app for other people, use the packaging scripts below.

A plain `cargo build` of the app leaves out the UI files, so the app looks for a dev server. To build without tauri-cli, run `cargo build --release --features tauri/custom-protocol`.

To work on the UI without computing, run `cd app && npm run dev` and open `http://localhost:5173/?demo=adj`.

The settings keys are defined in `lab/jobs.py`. After you change them, run `lab/gen_settings.py` to regenerate `cpp/src/settings.h`, then rebuild C++ and Rust.

### Packaging

On macOS:

```sh
python3 app/package/mac.py                # release/Bamgyeol.app and the dmg, signed and notarized
python3 app/package/mac.py --no-notarize  # stop after signing
python3 app/package/licenses.py           # release/bamgyeol-<version>-sources-macos.tar
```

`mac.py` builds ffmpeg from the official source with only the parts Bamgyeol uses (`app/package/ffmpeg.py`). It copies ffmpeg, the JXL tools, exiftool and vn-render into the app, and puts the license texts of every bundled part in `Contents/Resources/licenses`. Signing needs a Developer ID certificate. Notarization reads the keychain profile `notary`.

On Windows:

1. On the Mac, run `python3 app/package/licenses.py npm`. Copy `build/dist` and `build/npm-licenses` to the Windows checkout.
2. In the MSYS2 UCRT64 shell, run `python app/package/windows.py`. It builds ffmpeg, gathers the libheif tools and the license texts into `build/app/winparts`, and writes `release/bamgyeol-<version>-sources-windows.tar`.
3. Run `app\package\win.bat`. It builds the NSIS installer `Bamgyeol_<version>_x64-setup.exe`. Add `/S` to the installer for a silent install.

Upload the two source bundles to the same release as the app.

## Project layout

| Folder | Contents |
|---|---|
| `cpp/` | C++20 compute core. GPU code is in `cpp/src/gpu/`, the C API in `cpp/capi/vn_c.h` |
| `rust/` | Crate `vn` (input and output, render flow, memory planning) and the renderer `vn-render` |
| `app/` | User interface (Tauri 2 and React 19). The backend is in `app/src-tauri/src/`, the packaging scripts in `app/package/` |
| `lab/` | Python reference implementation and test tools |
| `build/` | Build output, not in git |
| `release/` | Finished apps, installers and source bundles, not in git |

## Tests

```sh
cd rust && cargo test                        # engine and renderer
cd app/src-tauri && cargo test --release     # app backend
cd app && npm run check && npm run lint      # UI type check and ESLint
cd app && npm run check:rules                # UI rules match rust/tests/ui_rules.json
cd lab && ../.venv/bin/python check_all.py   # Python reference checks
cd lab && ../.venv/bin/python cpp_bridge.py check_all.py   # the same checks on the C++ core
```

`lab/golden.py` checks whole renders. `make` runs `vn-render` with each settings combination on fixed inputs and records pixel hashes. `check` compares a new build against those hashes. The inputs are in `sample/` and `lab/out/`, which are not in git.

The app self-test opens a video or folder, previews it, walks through the Align tab and the queue, and writes one line per step (`app/src/auto.ts`).

```sh
VN_APP_AUTO=<source> VN_APP_AUTO_OUT=<output folder> VN_APP_AUTO_LOG=<log file> release/Bamgyeol.app/Contents/MacOS/Bamgyeol
```

To run the same test remotely, start the app with the same variables and `--server --port 7481`, then open `http://127.0.0.1:7481/` in headless Chrome (`--headless=new --user-data-dir=<empty folder>`). The app quits when the test ends.

## License

Bamgyeol is free software under the [GNU GPL v3 or later](LICENSE). You can use, change and share it. If you share a changed version, you must publish its source code under the same license. It comes with no warranty.

The app bundles [FFmpeg](https://ffmpeg.org) (GPLv3 build) and other programs, such as the JXL tools, LibRaw and ExifTool, each under its own license. Their license texts are in the app's licenses folder. Their source code is in the source bundles on [Releases](https://github.com/diopterme/bamgyeol/releases).
