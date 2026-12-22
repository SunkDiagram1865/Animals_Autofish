# Build AutofishEngine.exe (headless backend for the Vue web shell).
# Reuses the existing bot/OCR/hotkey sources in ..\src and links onnxruntime (dll already in dist).
$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$src  = Join-Path $root "src"
$eng  = Join-Path $root "engine"
$objd = Join-Path $eng "obj"
$dist = Join-Path $root "dist"
$deps = Join-Path (Split-Path -Parent $root) "_deps"

$msvc = "C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/MSVC/14.44.35207"
$sdk  = "C:/Program Files (x86)/Windows Kits/10"
$sdkVer = "10.0.26100.0"

$env:INCLUDE = @(
  "$msvc\include",
  "$sdk\Include\$sdkVer\ucrt",
  "$sdk\Include\$sdkVer\shared",
  "$sdk\Include\$sdkVer\um",
  "$deps\onnxruntime\build\native\include",
  "$src"
) -join ';'
$env:PATH = "$sdk\bin\$sdkVer\x64;$msvc\bin\HostX64\x64;$env:PATH"
$env:LIB = @("$msvc\lib\x64", "$sdk\Lib\$sdkVer\ucrt\x64", "$sdk\Lib\$sdkVer\um\x64") -join ';'
$cl = "$msvc\bin\HostX64\x64\cl.exe"

New-Item -ItemType Directory -Force -Path $objd | Out-Null
New-Item -ItemType Directory -Force -Path $dist | Out-Null

$sources = @(
  (Join-Path $eng "engine_main.cpp"),
  (Join-Path $src "common.cpp"),
  (Join-Path $src "config.cpp"),
  (Join-Path $src "logger.cpp"),
  (Join-Path $src "img.cpp"),
  (Join-Path $src "ocr.cpp"),
  (Join-Path $src "recognizer.cpp"),
  (Join-Path $src "input_ctl.cpp"),
  (Join-Path $src "winutil.cpp"),
  (Join-Path $src "bot.cpp"),
  (Join-Path $src "hotkeys.cpp"),
  (Join-Path $src "roi_overlay.cpp"),
  (Join-Path $src "toast_overlay.cpp")
)

Push-Location $objd
try {
  $common = @("/nologo", "/std:c++20", "/EHsc", "/MT", "/O2", "/utf-8", "/DUNICODE", "/D_UNICODE", "/DNOMINMAX", "/D_CRT_SECURE_NO_WARNINGS", "/W3", "/wd4244", "/wd4267", "/wd4996", "/Fo$objd\\", "/c")
  foreach ($s in $sources) {
    Write-Output ("CC " + (Split-Path -Leaf $s))
    & $cl @common "$s"
    if ($LASTEXITCODE -ne 0) { Write-Output "COMPILE FAILED: $s ($LASTEXITCODE)"; exit 1 }
  }
  $objs = Get-ChildItem -Path $objd -Filter *.obj | ForEach-Object { $_.FullName }
  $exe = Join-Path $dist "AutofishEngine.exe"
  & $cl /nologo @objs /Fe:"$exe" /link `
    /SUBSYSTEM:WINDOWS `
    /LIBPATH:"$deps\onnxruntime\runtimes\win-x64\native" `
    /LIBPATH:"$msvc\lib\x64" `
    /LIBPATH:"$sdk\Lib\$sdkVer\um\x64" `
    /LIBPATH:"$sdk\Lib\$sdkVer\ucrt\x64" `
    onnxruntime.lib ole32.lib user32.lib gdi32.lib gdiplus.lib shell32.lib advapi32.lib dwmapi.lib shcore.lib shlwapi.lib oleaut32.lib ws2_32.lib
  if ($LASTEXITCODE -ne 0) { Write-Output "LINK FAILED ($LASTEXITCODE)"; exit 1 }
} finally {
  Pop-Location
}
Write-Output ("ENGINE BUILD OK -> " + $exe)
