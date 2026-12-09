# Bamgyeol (밤결)

English · [한국어](README.md)

Bamgyeol removes noise from night-sky videos and timelapse photos on macOS and Windows. It lines up the stars and the ground across several neighboring frames and stacks them. It can also remove timelapse flicker, brighten stars and clean up specks such as satellite trails.

![The whole photo on top, three spots enlarged below with the original and the Bamgyeol result](.github/readme/en_noise.jpg)

This is a 4K video processed with the default settings. The three yellow boxes are enlarged 5×, with the original on the left and Bamgyeol on the right. The remaining noise is 11 to 14% of the original. Both sides of the enlargements are brightened equally so you can see the noise.

## Download

Get the latest version from [Releases](https://github.com/diopterme/Bamgyeol/releases/latest).

| System | File | Requirements |
|---|---|---|
| macOS | `Bamgyeol_<version>_aarch64.dmg` | Apple Silicon, macOS 27.2 or later |
| Windows | `Bamgyeol_<version>_x64-setup.exe` | 64-bit Windows. An NVIDIA GPU (RTX 20 series or newer) is used when present |

- On macOS, open the dmg and drag Bamgyeol into Applications. The app is signed and notarized.
- On Windows, run the installer. It installs into your user folder and needs no administrator rights. The installer is not signed, so SmartScreen may warn you. Click "More info", then "Run anyway".

## How it removes noise

Photos taken in the dark are grainy. This noise lands in different places in every frame, but the stars and hills don't change. If you average several frames, the stars and hills stay and the noise fades.

![Animation: noise goes down as more frames are stacked](.github/readme/en_why.webp)

In this scene, stacking 7 frames cut the noise to 43% of the original. Smoothing what was left brought it down to 12%.

Bamgyeol stacks 7 frames by default, and you can change that. Going up to 15 only takes the noise from 12% to 11%, and it takes about 1.9 times as long.

## Alignment

The stars and the ground are in slightly different places in each frame, so Bamgyeol lines them up before stacking. Choose Star align if the camera stood still and Motion align if it was moving.

### Star align (default)

![Star align animation](.github/readme/en_star.webp)

When the camera stands still, the hills stay in place and only the stars move. If you stack the frames as they are, the stars stretch into lines. If you shift whole frames to match the stars, the hills blur instead. Star align moves only the sky until the stars overlap, and leaves the ground alone. The animation uses every 7th frame to make the motion easier to see.

Bamgyeol finds the boundary between sky and ground for you. Check it on the Align tab and correct it with the brush and eraser if needed. It also detects power lines and poles in front of the sky and keeps them out of the sky area.

### Motion align

![Motion align animation](.github/readme/en_motion.webp)

If you shoot with a slider or a panning head, the ground moves too, and different parts of the picture move in different directions. Motion align splits the picture into small patches, measures how far each one moved, and moves it back before stacking. It can follow swaying trees and drifting clouds, but it's a little slower than Star align.

The yellow arrows in the animation show the motion measured in this scene, drawn 11 times longer.

If the camera was moving and you chose Star align, a yellow line on the Align tab tells you.

## Blend modes

Planes, satellites and car lights are in a different place in every frame, even after alignment. The blend mode decides what happens to them.

| Mode | Passing lights | Good for |
|---|---|---|
| Fine (default) | Stay as they are in the current frame | Most night skies |
| Strong | Disappear | Getting rid of planes and satellites |
| Average | Leave several faint lines | Scenes with no passing lights, when you want speed |
| Echo | Get a tail | Car lights or planes that should look like they're flowing |

All the animations below use the same scene with a passing plane.

### Fine

![Fine animation](.github/readme/en_fine.webp)

Fine compares the neighboring frames with the current one and blends only the parts that match. The red marks in the animation are the parts it skipped. The plane stays as it is in the current frame, and the sky comes out smooth because it's a blend of 7 frames.

### Strong

![Strong animation](.github/readme/en_strong.webp)

Strong compares the brightness of each spot across the 7 frames and cuts down any value that stands out in just one of them. A plane is in a different spot in each frame, so it disappears. Car lights and meteors go with it. Use Fine if you want to keep those.

### Average

![Average animation](.github/readme/en_average.webp)

Average blends the 7 frames equally, without comparing them. It's the fastest mode, but a plane leaves several faint lines.

### Echo

![Echo animation](.github/readme/en_echo.webp)

Echo leaves a tail along the path of a plane or a car. It stacks the current frame and the 6 before it, oldest first. Each time it adds a frame, it dims the stack a little and keeps the brighter pixel at each spot. Light in the current frame keeps its full brightness, and older light is fainter.

Use "Echo length" to adjust the tail. The default is 0.6. The sky in this scene is bright enough to hide the tail at that setting, so the animation uses 0.9.

Echo leaves more noise than Fine. In this scene, 19% of the original noise remained with Echo and 12% with Fine. Turning on "Fine mode" reduces it further.

## Flicker, stars and specks

### Removing flicker

![Animation: local flicker is evened out cell by cell](.github/readme/en_flicker.webp)

The brightness of timelapse photos varies a little from one to the next, so the video flickers. Bamgyeol compares neighboring frames and evens out the overall brightness, then divides the picture into cells and corrects each cell. It ignores spots where a plane or satellite passed. This is on by default.

The flicker in the animation was added on purpose and exaggerated.

### Brighten stars

![Off on the left, Brighten stars at 3× on the right](.github/readme/star_boost.jpg)

This makes the stars up to 3 times brighter and leaves the sky almost unchanged. It's off on the left and set to 3× on the right.

### Remove specks

![Off on the left, Remove specks on the right](.github/readme/dust.jpg)

This removes thin lines and dots that appear in only one frame, such as satellite trails, meteors and dust. The right side has it turned on. Wide, bright planes may remain. If they do, switch the blend mode to Strong. It works only with Star align and is off by default.

## Usage

Go through the tabs from left to right.

### 1. Open

Pick a video file or a photo folder, or drop it on the window. The app shows the middle frame, the size, the frame count and the color format, then moves on to the Align tab when it finishes opening.

![Open tab](.github/readme/en_open.jpg)

### 2. Align

Choose the alignment mode and check how the app split the sky from the ground. Orange marks the sky and the yellow line is the boundary. Fix wrong areas with the brush and the eraser in the toolbar on the left. The app measures the noise level on its own, and you can also measure it yourself with the box tool.

![Align tab](.github/readme/en_align.jpg)

### 3. Blend · Preview

Set the blend mode, the number of frames to stack and the other settings. Drag the line in the middle of the picture to compare the original (left) with the result (right), and scroll to zoom. Use the strip at the bottom to look at other frames. Click ⓘ next to a setting for an animated explanation.

![Blend · Preview tab](.github/readme/en_blend.jpg)

### 4. Save · Jobs

Choose the format (ProRes, HEVC or H.264 for video, JXL, TIFF and others for photos) and the destination, then add the job to the queue. Jobs run one at a time from the top. You can pause a job and resume it later.

![Save · Jobs tab](.github/readme/en_save.jpg)

### 5. Settings

Set the save defaults, the compute device, the memory limit and the color theme. The About section shows the version and the licenses.

![Settings tab](.github/readme/en_settings.jpg)

## Other features

- Opens a video (ProRes, HEVC, H.264 and others) or a folder of photos (JXL, TIFF, PNG, JPG, HEIC, AVIF, RAW).
- Supports sRGB, P3 and Rec.2020 color. Supports SDR, PQ (including Dolby Vision), HLG and gain maps, in 8, 10 or 16 bit.
- Processes frames larger than 8K in strips, so they fit in memory.
- Saves videos as ProRes (default), HEVC or H.264, and photos as HEIC, TIFF, PNG, JPG, JXL or AVIF. It keeps HDR metadata, color tags and EXIF. Result names end with `_denoised`.
- Computes on the GPU with Metal on macOS and CUDA on Windows. Without a supported GPU it uses the CPU.
- Can run as a server, so you can use it from a browser on another device.
- Shows Korean on a Korean system and English on any other.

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

The app bundles [FFmpeg](https://ffmpeg.org) (GPLv3 build) and other programs, such as the JXL tools, LibRaw and ExifTool, each under its own license. Their license texts are in the app's licenses folder. Their source code is in the source bundles on [Releases](https://github.com/diopterme/Bamgyeol/releases).
