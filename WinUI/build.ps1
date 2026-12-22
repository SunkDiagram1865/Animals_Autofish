$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$deps = Join-Path $root "_deps"
# Optional alternative Windows App SDK version dir (contains winappsdk/, winruntime/, proj/, app.manifest).
$verdir = if ($env:WINAPPSDK_VER_DIR) { $env:WINAPPSDK_VER_DIR } else { $deps }
$manifest = if (Test-Path (Join-Path $verdir "app.manifest")) { Join-Path $verdir "app.manifest" } else { Join-Path $PSScriptRoot "app.manifest" }
$src  = Join-Path $PSScriptRoot "src"
$objd = Join-Path $PSScriptRoot "obj"
$dist = Join-Path $PSScriptRoot "dist"

$msvc = "C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/MSVC/14.44.35207"
$sdk  = "C:/Program Files (x86)/Windows Kits/10"
$sdkVer = "10.0.26100.0"

$env:INCLUDE = @(
  "$msvc\include",
  "$sdk\Include\$sdkVer\ucrt",
  "$sdk\Include\$sdkVer\shared",
  "$sdk\Include\$sdkVer\um",
  "$sdk\Include\$sdkVer\winrt",
  "$sdk\Include\$sdkVer\cppwinrt",
  "$verdir\proj",
  "$verdir\proj\winrt",
  "$deps\onnxruntime\build\native\include",
  "$src"
) -join ';'
$env:PATH = "$sdk\bin\$sdkVer\x64;$msvc\bin\HostX64\x64;$env:PATH"
$env:LIB = @("$msvc\lib\x64", "$sdk\Lib\$sdkVer\ucrt\x64", "$sdk\Lib\$sdkVer\um\x64") -join ';'
$cl = "$msvc\bin\HostX64\x64\cl.exe"

New-Item -ItemType Directory -Force -Path $objd | Out-Null
New-Item -ItemType Directory -Force -Path $dist | Out-Null

$sources = @()
if ($args.Count -gt 0) {
  foreach ($a in $args) { $sources += (Join-Path $src $a) }
} else {
  $sources = Get-ChildItem -Path $src -Filter *.cpp | ForEach-Object { $_.FullName }
}

$link = $true
if ($env:WINUI_OBJ_ONLY -eq "1") { $link = $false }

Push-Location $objd
try {
  $common = @("/nologo", "/std:c++20", "/EHsc", "/MT", "/O2", "/utf-8", "/DUNICODE", "/D_UNICODE", "/DNOMINMAX", "/D_CRT_SECURE_NO_WARNINGS", "/W3", "/wd4244", "/wd4267", "/wd4996", "/Fo$objd\\", "/c")
  foreach ($s in $sources) {
    Write-Output "CC $s"
    & $cl @common "$s"
    if ($LASTEXITCODE -ne 0) { Write-Output "COMPILE FAILED: $s ($LASTEXITCODE)"; exit 1 }
  }
  if (-not $link) { Write-Output "OBJ OK"; exit 0 }

  $objs = Get-ChildItem -Path $objd -Filter *.obj | ForEach-Object { $_.FullName }
  # Embed exe icon + version info
  $rcExe = "$sdk\bin\$sdkVer\x64\rc.exe"
  $res = Join-Path $objd "app.res"
  Write-Output "RC app.rc"
  & $rcExe /nologo /c 65001 /fo "$res" (Join-Path $PSScriptRoot "app.rc")
  if ($LASTEXITCODE -ne 0) { Write-Output "RC FAILED ($LASTEXITCODE)"; exit 1 }
  $objs += $res
  $exeName = if ($env:WINUI_EXE_NAME) { $env:WINUI_EXE_NAME } else { "PartyAnimalsFishingBot.exe" }
  $exe = Join-Path $dist $exeName
  & $cl /nologo @objs /Fe:"$exe" /link `
    /LIBPATH:"$verdir\winappsdk\lib\win10-x64" `
    /LIBPATH:"$deps\onnxruntime\runtimes\win-x64\native" `
    /LIBPATH:"$msvc\lib\x64" `
    /LIBPATH:"$sdk\Lib\$sdkVer\um\x64" `
    /LIBPATH:"$sdk\Lib\$sdkVer\ucrt\x64" `
    Microsoft.WindowsAppRuntime.lib windowsapp.lib onnxruntime.lib `
    ole32.lib user32.lib gdi32.lib gdiplus.lib shell32.lib advapi32.lib dwmapi.lib shcore.lib shlwapi.lib oleaut32.lib `
    /MANIFEST:EMBED /MANIFESTINPUT:"$manifest" /MANIFESTUAC:NO
  if ($LASTEXITCODE -ne 0) { Write-Output "LINK FAILED ($LASTEXITCODE)"; exit 1 }
} finally {
  Pop-Location
}

if ($env:WINUI_NO_DIST -ne "1") {
  Write-Output "COPY runtime"
  Copy-Item -Path (Join-Path $verdir "winruntime\*") -Destination $dist -Recurse -Force
  $ortdll = Join-Path $deps "onnxruntime\runtimes\win-x64\native\onnxruntime.dll"
  if (Test-Path $ortdll) { Copy-Item $ortdll $dist -Force }
  foreach ($sub in @("assets", "models")) {
    $d = Join-Path $PSScriptRoot $sub
    if (Test-Path $d) {
      $t = Join-Path $dist $sub
      New-Item -ItemType Directory -Force -Path $t | Out-Null
      Copy-Item -Path (Join-Path $d "*") -Destination $t -Recurse -Force
    }
  }
}
Write-Output "BUILD OK -> $dist\PartyAnimalsFishingBot.exe"
