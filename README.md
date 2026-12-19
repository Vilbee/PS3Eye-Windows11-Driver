<p align="center">
  <img src="docs/icon.png" width="96" height="96" alt="PS3 Eye Camera">
</p>

<h1 align="center">PS3 Eye Camera for Windows 11</h1>

<p align="center">
  <b>English</b> | <a href="README.tr.md">Türkçe</a>
</p>

User-mode Windows 11 webcam driver and settings utility for the Sony PlayStation 3 Eye (`VID_1415&PID_2000`).

Uses Microsoft's built-in WinUSB driver and Windows 11 Media Foundation, so it works as a regular webcam without a tray app running in the background.

## Features

- Appears natively as `PS3 Eye Camera` in OpenTrack, OBS, Discord, Windows Camera, and browsers
- On-demand: powers on only when an app opens the camera, shuts off immediately on close
- `640×480` @ 30 / 40 / 50 / 60 / 75 FPS
- `320×240` @ 30 / 60 / 75 / 90 / 100 / 125 / 150 / 187 FPS
- 8-bit RAW Bayer USB streaming (~23 MB/s at 640×480 75 FPS)
- Compatible with Memory Integrity / Core Isolation and anti-cheats
- Preserves the built-in 4-mic array
- Settings window for resolution, FPS, exposure, gain, white balance, and flip

## Download

Available on the [Releases](../../releases) page (requires 64-bit Windows 11, Build 22000+):

- **`PS3EyeCamera-Setup.exe`** — Standard installer.
- **`PS3EyeCamera-Portable.zip`** — Zero-trace portable build (active while open/minimized, cleans up on exit).
- **`PS3Eye-DriverCleaner.exe`** — Optional tool to remove old CL-Eye, Zadig (`libusb-win32`/`libusbK`), or PSCam4Win drivers for the PS3 Eye ([script source](tools/Clean-OldPS3EyeDrivers.ps1)).

## Usage

1. If you had CL-Eye or Zadig drivers installed for the PS3 Eye, run `PS3Eye-DriverCleaner.exe` first and replug the camera.
2. Plug in the PS3 Eye and run `PS3EyeCamera-Setup.exe` (or `PS3EyeCamera-Portable.exe`).

## Build from source

Requires [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) (`ucrt-x86_64`) on `PATH` (or `$env:LLVM_MINGW_BIN`).

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

## Acknowledgments & License

Thanks to the contributors behind Linux `gspca_ov534`, `inspirit/PS3EYEDriver`, and `PSCam4Windows` for documenting the OV534 / OV772x hardware protocol and Windows 11 virtual camera pipeline.

Licensed under [GPL-2.0](LICENSE).
