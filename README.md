# Bamgyeol (밤결)

English · [한국어](README.ko.md)

Bamgyeol removes noise from night-sky videos and timelapse photo sequences on macOS and Windows. It aligns neighbouring frames and stacks them. It also removes flicker, brightens stars and removes specks.

## What it does

- Input is a video (ProRes, HEVC, H.264 and others) or a folder of photos (JXL, TIFF, PNG, JPG, HEIC, AVIF, RAW).
- Color: sRGB, P3, Rec.2020. Brightness: SDR, PQ (including Dolby Vision), HLG, gain maps. 8, 10 and 16 bit. Frames larger than 8K are processed in strips.
- Four blend modes: Fine (default), Strong, Average, and Echo (lights from past frames fade out slowly).
- Two alignment modes. Star align moves the sky and the ground separately. Motion align moves each small tile on its own, for videos where the camera moves.
- Videos are saved as ProRes (default), HEVC or H.264. Photos are saved as HEIC, TIFF, PNG, JPG, JXL or AVIF. HDR metadata, color tags and EXIF are kept, and the result name ends with `_denoised`.
- GPU: Metal on macOS, CUDA on Windows (RTX 20 series or newer). Without a GPU it runs on the CPU.
- Tabs: Open, Align (sky and ground boundary, noise measurement), Blend · Preview (settings), Save · Jobs, Settings. The queue renders jobs one after another and can pause and resume.
- Use it as an app on the same computer, or run it as a server and use it from a browser on another device (see "Remote use" below).
- The screen follows the system language: Korean on a Korean system, English otherwise.

## Folders

| Folder | Contents |
|---|---|
| `cpp/` | C++20 compute core. GPU code in `cpp/src/gpu/`, C API in `cpp/capi/vn_c.h` |
| `rust/` | Crate `vn` (input/output, render flow, memory planning) and the final renderer `vn-render` |
| `app/` | User interface (Tauri 2 + React 19). Backend in `app/src-tauri/src/` (`session/`, `jobs/`, `cmds/`, `server.rs`, `ws.rs`) |
| `lab/` | Python reference implementation and test tools |
| `build/` | All build output. Created by builds, not in git |
| `release/` | Finished macOS app and dmg. Created by `mac.py`, not in git |

## Build

You need:

- CMake, Rust (cargo), Node.js, tauri-cli 2
- A Python venv `.venv`: `python3 -m venv .venv && .venv/bin/pip install -r lab/requirements.txt`
- macOS: `brew install pkgconf x264 x265 aom jpeg-xl libraw exiftool`. `mac.py` builds ffmpeg and ffprobe from the official source with only the parts Bamgyeol uses (`app/package/ffmpeg.py`).
- Windows: point the variables at the top of `win.bat` to folders with ffmpeg, ffprobe, cjxl, djxl, exiftool, LibRaw and libheif.

```sh
# C++ Python module (for lab tests)
cmake -S cpp -B build/cpp -DPYTHON_EXE=$PWD/.venv/bin/python && cmake --build build/cpp -j8

# Renderer, written to build/rust/release/vn-render
cd rust && cargo build --release

# App (for development, without the bundled tools)
cd app && npm install && cargo tauri build
```

- Build the macOS app for other people with `python3 app/package/mac.py`. It writes `release/Bamgyeol.app` and a dmg. The app contains ffmpeg, the JXL tools, exiftool, vn-render and the license texts of everything bundled (`Contents/Resources/licenses`). It needs macOS 27.2 or later. The script signs the app with a Developer ID and sends the dmg to Apple for notarization (`--no-notarize` stops after signing). An app built with only `cargo tauri build` has no tools and fails with an ffprobe error.
- Build the source bundle of the bundled programs with `python3 app/package/licenses.py` (`release/bamgyeol-<version>-sources-macos.tar`). Upload it to the same release as the app.
- For Windows, first run `python app/package/windows.py` in the MSYS2 UCRT64 shell. It builds ffmpeg, gathers the libheif tools and the license texts into `build/app/winparts`, and writes `release/bamgyeol-<version>-sources-windows.tar`. Then `app\package\win.bat` builds the NSIS installer `Bamgyeol_<version>_x64-setup.exe`. It installs into the user folder; add `/S` for a silent install. The UI files in `build/dist` and the npm license texts in `build/npm-licenses` (`python3 app/package/licenses.py npm`) are made on the Mac and copied over.
- A plain `cargo build` of the app leaves out the UI files, so the app looks for a dev server. To build without tauri-cli, use `cargo build --release --features tauri/custom-protocol`.
- Settings keys are defined in one place, `lab/jobs.py`. After changing it, run `lab/gen_settings.py` to regenerate `cpp/src/settings.h`, then rebuild C++ and Rust. `gen_settings.py --check` only checks that the two match.

## Run

- The app is `release/Bamgyeol.app` on macOS and "Bamgyeol" in the Start menu on Windows.
- Renderer only: `vn-render all <video file|photo folder> <output folder> [--settings JSON] [--format …] [--video prores|hevc|h264] …`. All options: `vn-render all --help`. Settings table: `vn-render schema`.
- UI only, without computing: `cd app && npm run dev`, then open `http://localhost:5173/?demo=adj`.

## Remote use (server)

Run Bamgyeol without a window on a server computer (macOS or Windows) and use the same screen from a browser on another device. Computing, sources and results all stay on the server; the browser only receives preview images.

```sh
# macOS
release/Bamgyeol.app/Contents/MacOS/Bamgyeol --server            # other port: --port 8000
# Windows (runs in the background without a console window)
"%LOCALAPPDATA%\Bamgyeol\Bamgyeol.exe" --server
```

- Open `http://<server address>:7480` in a browser on another device.
- The address and errors go to `server.log` in the app data folder: `~/Library/Application Support/kr.vn.app/` on macOS, `%APPDATA%\kr.vn.app\` on Windows.
- To stop it: `Ctrl+C` or `pkill -f "Bamgyeol --server"` on macOS, `taskkill /IM Bamgyeol.exe` on Windows.
- Only one of the app and the server runs on a computer. The one started later says Bamgyeol is already running and quits.
- The queue and app data are shared with the app. Waiting jobs start as soon as the server starts.
- Remotely, files and folders are picked on the server's drives. Drag and drop and the "show result/folder" buttons are not available. Settings and recent items are stored per browser. Reloading the page keeps the open source, the current tab and the sky brush strokes (they are lost when the server restarts).
- On a phone in portrait (width 760 or less), the picture is on top and the settings below; zoom with two fingers.
- The server handles up to 64 requests at once and answers 503 beyond that.
- On Windows, allow it in the firewall the first time so other devices can connect.

> **Warning**: there is no login. Anyone who knows the address can see the server's files and write results. Use it only on a local network or Tailscale. Do not expose it to the internet with port forwarding or a reverse proxy.

## Tests

```sh
cd rust && cargo test                        # engine and renderer (preview equals final output, UI rule table, ...)
cd app/src-tauri && cargo test --release     # app backend (open, sky mask, server, folder listing)
cd app && npm run check && npm run lint      # UI type check, ESLint
cd app && npm run check:rules                # UI rules that mirror the engine match rust/tests/ui_rules.json
cd lab && ../.venv/bin/python check_all.py   # Python reference checks
cd lab && ../.venv/bin/python cpp_bridge.py check_all.py   # the same checks on the C++ core
```

- `lab/golden.py` checks whole renders. It runs `vn-render` for each settings combination on fixed inputs and records pixel hashes (`make`), then checks that they stay the same after a code change (`check`). The inputs live in `sample/` and `lab/out/` and are not in git.
- The app self-test clicks through open, preview, the Align tab and the queue by itself and writes one line per step (`app/src/auto.ts`).
  ```sh
  VN_APP_AUTO=<source> VN_APP_AUTO_OUT=<output folder> VN_APP_AUTO_LOG=<log file> release/Bamgyeol.app/Contents/MacOS/Bamgyeol
  ```
  With the same variables, start `--server --port 7481` and connect with Chrome (`--headless=new --user-data-dir=<empty folder> http://127.0.0.1:7481/`) to run the same test in remote mode. The app and server quit by themselves at the end.

## License

Bamgyeol is free software under the [GNU GPL v3 or later](LICENSE). Anyone can use, change and share it. If you share a changed version, you must publish its code under the same license. It comes with no warranty.

The app bundles [FFmpeg](https://ffmpeg.org) (GPLv3 build) and other parts such as the JXL tools, LibRaw and ExifTool, each under its own license. The license texts are in the app's licenses folder, and the source code is on [Releases](https://github.com/diopterme/bamgyeol/releases) next to the app.
