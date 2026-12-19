$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$Src  = Join-Path $Root "src"
$Out  = Join-Path $Root "build"

# Locate llvm-mingw toolchain via $env:LLVM_MINGW_BIN or PATH
$CXX = $null
$RC  = $null
if ($env:LLVM_MINGW_BIN -and (Test-Path (Join-Path $env:LLVM_MINGW_BIN "x86_64-w64-mingw32-clang++.exe"))) {
    $CXX = Join-Path $env:LLVM_MINGW_BIN "x86_64-w64-mingw32-clang++.exe"
    $RC  = Join-Path $env:LLVM_MINGW_BIN "x86_64-w64-mingw32-windres.exe"
} elseif (Get-Command "x86_64-w64-mingw32-clang++.exe" -ErrorAction SilentlyContinue) {
    $CXX = (Get-Command "x86_64-w64-mingw32-clang++.exe").Source
    $RC  = (Get-Command "x86_64-w64-mingw32-windres.exe").Source
}
if (-not $CXX) {
    throw "llvm-mingw (x86_64-w64-mingw32-clang++.exe) not found. Add it to PATH or set `$env:LLVM_MINGW_BIN."
}

New-Item -ItemType Directory -Force -Path $Out | Out-Null

$CommonFlags = @(
    "-std=c++17", "-O2", "-Wall", "-Wextra",
    "-finput-charset=UTF-8", "-fexec-charset=UTF-8",
    "-DUNICODE", "-D_UNICODE", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX",
    "-D_WIN32_WINNT=0x0A00",
    "-static-libgcc", "-static-libstdc++", "-Wl,-Bstatic", "-lwinpthread", "-Wl,-Bdynamic"
)

Write-Host "=== 1. Building PS3EyeVCam.dll ==="
& $CXX -shared @CommonFlags `
    "$Src\Ps3EyeWinUsb.cpp" `
    "$Src\VCamSource.cpp" `
    "$Src\DllMain.cpp" `
    "$Src\PS3EyeVCam.def" `
    -o "$Out\PS3EyeVCam.dll" `
    -lwinusb -lsetupapi -lmfplat -lmfuuid -lole32 -loleaut32 -ladvapi32 -luuid
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== 2. Building PS3EyeVCamCtl.exe ==="
& $CXX @CommonFlags -municode `
    "$Src\Ps3EyeWinUsb.cpp" `
    "$Src\PS3EyeVCamCtl.cpp" `
    -o "$Out\PS3EyeVCamCtl.exe" `
    -lwinusb -lsetupapi -lmfplat -lmfuuid -lole32 -ladvapi32 -luuid
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== 3. Building PS3EyeSettings.exe ==="
& $RC -I "$Src" "$Src\app.rc" -O coff -o "$Out\app.res"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $CXX @CommonFlags -municode -mwindows `
    "$Src\PS3EyeSettings.cpp" `
    "$Out\app.res" `
    -o "$Out\PS3EyeSettings.exe" `
    -lmf -lmfplat -lmfreadwrite -lmfuuid -lole32 -ladvapi32 -lgdi32 -luser32 -lcomctl32 -ldwmapi -luuid
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== 4. Building PS3EyeCamera-Setup.exe (Installer) ==="
& $RC -I "$Src" "$Src\setup.rc" -O coff -o "$Out\setup.res"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $CXX @CommonFlags -municode -mwindows `
    "$Src\Ps3EyeWinUsb.cpp" `
    "$Src\SetupMain.cpp" `
    "$Out\setup.res" `
    -o "$Out\PS3EyeCamera-Setup.exe" `
    -lwinusb -lsetupapi -lole32 -lshell32 -ladvapi32 -lcrypt32 -lwintrust -lgdi32 -luser32 -lcomctl32 -ldwmapi -luuid
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== 5. Building PS3EyeCamera-Portable.exe & ZIP ==="
& $RC -I "$Src" "$Src\portable.rc" -O coff -o "$Out\portable.res"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $CXX @CommonFlags -municode -mwindows `
    "$Src\Ps3EyeWinUsb.cpp" `
    "$Src\PortableMain.cpp" `
    "$Out\portable.res" `
    -o "$Out\PS3EyeCamera-Portable.exe" `
    -lwinusb -lsetupapi -lmf -lmfplat -lmfreadwrite -lmfuuid -lole32 -ladvapi32 -lcrypt32 -lwintrust -lgdi32 -luser32 -lcomctl32 -ldwmapi -luuid
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$zipPath = Join-Path $Out "PS3EyeCamera-Portable.zip"
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
Compress-Archive -Path (Join-Path $Out "PS3EyeCamera-Portable.exe") -DestinationPath $zipPath -CompressionLevel Optimal

Write-Host "=== 6. Building PS3Eye-DriverCleaner.exe ==="
& $RC -I "$Src" "$Src\cleaner.rc" -O coff -o "$Out\cleaner.res"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $CXX @CommonFlags -municode -mwindows `
    "$Src\DriverCleaner.cpp" `
    "$Out\cleaner.res" `
    -o "$Out\PS3Eye-DriverCleaner.exe" `
    -luser32 -ladvapi32
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== Build succeeded ==="
Get-ChildItem $Out | Where-Object { $_.Extension -in ".exe", ".dll", ".zip" } | Format-Table Name, @{N='SizeMB';E={[Math]::Round($_.Length/1MB,2)}}, Length -AutoSize
