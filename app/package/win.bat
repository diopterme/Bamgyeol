@echo off
rem Windows installer (NSIS): build vn-render (CUDA) + app, gather tools into build\app\pkg, cargo tauri build.
rem First run app\package\windows.py in the MSYS2 UCRT64 shell: it builds ffmpeg and writes build\app\winparts
rem (ffmpeg, ffprobe and libheif tools with their DLLs, and the license texts of everything bundled).
rem Tool folders (override with set before running): JXL_DIR EXIFTOOL_DIR LIBRAW_DIR LIBJXL_DIR CUDA_PATH VCVARS
rem Needs: VS 2026 C++ tools, cargo, tauri-cli (cargo install tauri-cli --version "^2" --locked). build\dist is built on the Mac.
setlocal
set "HERE=%~dp0"
set "ROOT=%HERE%..\.."
if not defined JXL_DIR set "JXL_DIR=C:\vn\jxl\x64-windows-static\bin"
if not defined EXIFTOOL_DIR set "EXIFTOOL_DIR=C:\vn\exiftool"
if not defined LIBRAW_DIR set "LIBRAW_DIR=C:\vn\libraw"
if not defined LIBJXL_DIR set "LIBJXL_DIR=C:\vn\jxl\x64-windows-md"
if not defined CUDA_PATH set "CUDA_PATH=C:\vn\cuda"
if not defined VCVARS set "VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
set "PATH=C:\Windows\system32;C:\Windows;C:\Program Files\Git\cmd;%USERPROFILE%\.cargo\bin"
rem a wrong VS path would otherwise surface later as an unrelated cargo/CMake error
set "VSINSTALLDIR="
call "%VCVARS%" >nul
if errorlevel 1 (echo vcvars64.bat failed, check VCVARS& exit /b 1)
if not defined VSINSTALLDIR (echo vcvars64.bat did not set up VS, check VCVARS& exit /b 1)
set VN_CUDA=1
set "CUDAToolkit_ROOT=%CUDA_PATH%"
set "CUDACXX=%CUDA_PATH%\bin\nvcc.exe"

cd /d "%ROOT%\rust" || exit /b 1
cargo build --release || exit /b 1

set "PKG=%ROOT%\build\app\pkg"
set "PARTS=%ROOT%\build\app\winparts"
if not exist "%PARTS%\licenses\NOTICE.txt" (echo build\app\winparts missing, run app\package\windows.py in MSYS2 first& exit /b 1)
if exist "%PKG%" rmdir /s /q "%PKG%"
mkdir "%PKG%\tools\exiftool" || exit /b 1
copy /y "%ROOT%\build\rust\release\vn-render.exe" "%PKG%\" >nul || exit /b 1
copy /y "%LIBRAW_DIR%\bin\libraw.dll" "%PKG%\" >nul || exit /b 1
for %%t in (cjxl djxl jxlinfo) do copy /y "%JXL_DIR%\%%t.exe" "%PKG%\tools\" >nul || exit /b 1
copy /y "%EXIFTOOL_DIR%\exiftool.exe" "%PKG%\tools\exiftool\" >nul || exit /b 1
robocopy "%EXIFTOOL_DIR%\exiftool_files" "%PKG%\tools\exiftool\exiftool_files" /e /nfl /ndl /njh /njs /np >nul
if errorlevel 8 exit /b 1
robocopy "%PARTS%\tools" "%PKG%\tools" /e /nfl /ndl /njh /njs /np >nul
if errorlevel 8 exit /b 1
robocopy "%PARTS%\licenses" "%PKG%\licenses" /e /nfl /ndl /njh /njs /np >nul
if errorlevel 8 exit /b 1

if not exist "%ROOT%\build\dist\index.html" (echo build\dist missing, build the screen on the Mac and send it& exit /b 1)
cd /d "%ROOT%\app" || exit /b 1
cargo tauri build || exit /b 1
dir /b "%ROOT%\build\app\release\bundle\nsis\*.exe"
