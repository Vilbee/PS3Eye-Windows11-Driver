<p align="center">
  <img src="docs/icon.png" width="96" height="96" alt="PS3 Eye Camera">
</p>

<h1 align="center">PS3 Eye Camera (Windows 11)</h1>

<p align="center">
  <a href="README.md">English</a> | <b>Türkçe</b>
</p>

Sony PlayStation 3 Eye (`VID_1415&PID_2000`) için Windows 11 webcam sürücüsü ve ayar aracı.

Microsoft'un yerleşik WinUSB sürücüsü ve Windows 11 Media Foundation üzerinden çalışır; arka planda çalışan bir tray uygulaması gerektirmez.

## Özellikler

- OpenTrack, OBS, Discord, Windows Kamera ve tarayıcılarda doğrudan `PS3 Eye Camera` olarak görünür
- Yalnızca bir uygulama kamerayı açtığında çalışır, kapanınca anında durur
- `640×480` @ 30 / 40 / 50 / 60 / 75 FPS
- `320×240` @ 30 / 60 / 75 / 90 / 100 / 125 / 150 / 187 FPS
- USB üzerinden 8-bit RAW Bayer akışı (640×480 75 FPS'de ~23 MB/s)
- Bellek Bütünlüğü (Core Isolation) ve anti-cheat sistemleriyle uyumlu
- Dahili 4'lü mikrofon dizisine dokunmaz
- Çözünürlük, FPS, pozlama, kazanç, beyaz dengesi ve çevirme ayar penceresi

## İndirme

[Releases](../../releases) sayfasından indirilebilir (64-bit Windows 11, Build 22000+ gerekir):

- **`PS3EyeCamera-Setup.exe`** — Standart kurulum.
- **`PS3EyeCamera-Portable.zip`** — Kurulumsuz taşınabilir sürüm (açık/simge durumundayken çalışır, kapanınca iz bırakmaz).
- **`PS3Eye-DriverCleaner.exe`** — Eski CL-Eye, Zadig (`libusb-win32`/`libusbK`) veya PSCam4Win sürücülerini temizlemek için isteğe bağlı araç ([PowerShell kaynak kodu](tools/Clean-OldPS3EyeDrivers.ps1)).

## Kullanım

1. Daha önce PS3 Eye için CL-Eye veya Zadig sürücüsü kurulduysa önce `PS3Eye-DriverCleaner.exe` çalıştırıp kamerayı çıkarıp takın.
2. Kamerayı takın ve `PS3EyeCamera-Setup.exe` (veya `PS3EyeCamera-Portable.exe`) dosyasını çalıştırın.

## Kaynak koddan derleme

`PATH` üzerinde (veya `$env:LLVM_MINGW_BIN` ile) [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) (`ucrt-x86_64`) gerekir.

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

## Teşekkür ve Lisans

OV534 / OV772x donanım protokolünü ve Windows 11 sanal kamera yapısını belgeleyen Linux `gspca_ov534`, `inspirit/PS3EYEDriver` ve `PSCam4Windows` topluluklarına teşekkürler.

[GPL-2.0](LICENSE) ile lisanslanmıştır.
